#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "LightmapBakePass.h"
#include "LightmapUnwrapper.h"
#include "LensFlarePass.h"
#include "MaterialManager.h"
#include "Shadows.h"
#include "MeshRenderer.h"
#include "Scene.h"

#include <imgui.h>

#include <filesystem>

using namespace Radion;

namespace
{
// Baked lightmap output (mesh, material, PNG) lives in its own subfolder,
// separate from the source assets - the CLI baker (tools/lightmapbake)
// writes here too, so either one can produce what this demo loads.
const char* kLightmapDir = RADION_ASSET_DIR "/lightmaps";

bool ensureLightmapDirectory()
{
    std::error_code error;
    const std::filesystem::path directory(kLightmapDir);
    if (std::filesystem::is_directory(directory, error))
        return true;
    error.clear();
    if (std::filesystem::create_directories(directory, error))
        return true;
    Log::error("LightmapDemo: nao foi possivel criar a pasta de output '%s': %s", kLightmapDir,
              error.message().c_str());
    return std::filesystem::is_directory(directory);
}
}

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Lightmap Test";
    if (!engine.initialize(config))
        return 1;
    Log::setMode(LogMode::Verbose);

    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    files.addSearchPath(RADION_ASSET_DIR "/shaders");
    files.addSearchPath(kLightmapDir);

    const bool hasBakedMesh =
        files.exists("room_baked.rmesh") && files.exists("room_baked.mat");
    MeshData data;
    if (hasBakedMesh)
    {
        if (!Assets().importMesh("room_baked.rmesh", data))
        {
            Log::error("LightmapDemo: nao foi possivel carregar room_baked.rmesh");
            return 1;
        }
        MaterialManager::getSingleton().load("room_baked.mat", data.materials);
        Log::info("LightmapDemo: mesh baked carregada (room_baked.rmesh)");
    }
    else
    {
        MeshData source;
        if (!Assets().importMesh("models/room.obj", source))
        {
            Log::error("LightmapDemo: nao foi possivel carregar models/room.obj");
            return 1;
        }
        if (source.materials.empty())
        {
            Material material;
            material.flags = MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
            material.params.baseColor = glm::vec4(0.75f, 0.78f, 0.82f, 1.0f);
            source.materials.push_back(material);
            for (SubMesh& submesh : source.submeshes)
                submesh.materialSlot = 0;
        }

        LightmapUnwrapSettings settings;
        settings.resolution = 512;
        settings.padding = 8;
        settings.texelsPerUnit = 8.0f;
        if (!LightmapUnwrapper().unwrap(source, data, settings))
        {
            Log::error("LightmapDemo: unwrap falhou");
            return 1;
        }
    }
    Assets().computeBounds(data);
    Assets().computeSubMeshBounds(data);
    MeshHandle mesh = Assets().createMesh(data);
    if (!mesh.valid())
        return 1;

    Scene scene;
    GameObject* object = scene.createGameObject("Room");
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    object->setRotation(glm::vec3(0, 180.0f, 0));
    object->setStatic(true);
    scene.rebuildStaticIndex();

    const glm::vec3 center = data.bounds.center();
    const f32 radius = glm::max(data.bounds.radius(), 1.0f);
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(radius * 0.5f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(center + glm::vec3(0, radius * 0.4f, radius * 1.8f));
    cameraObject->lookAt(center);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.01f, radius * 10.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.95f, 0.85f));
    sun->setCastShadows(true);
    sun->setIntensity(1.0f);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 45.0f;
    engine.sky().updateSun();
    sunObject->lookAt(-engine.sky().sunDirection);
    if (LensFlarePass* flare = engine.lensFlare())
        flare->enabled = false;

    // Never baked (LightmapBakePass only ever traces the sun) - this is
    // here specifically to check that a lightmapped material still lights
    // and self-shadows from a dynamic point light in real time, on top of
    // the baked result. See HAS_LIGHTMAP in lit.frag.
    GameObject* pointLightObject = scene.createGameObject("PointLight (teste)");
    pointLightObject->setPosition(center + glm::vec3(radius * 0.6f, radius * 0.5f, radius * 0.3f));
    PointLight* pointLight = pointLightObject->addComponent<PointLight>();
    pointLight->setColor(glm::vec3(0.3f, 0.6f, 1.0f));
    pointLight->setIntensity(6.0f);
    pointLight->setRange(radius * 2.0f);
    pointLight->setCastShadows(true);

    LightmapBakePass baker;
    bool baked = hasBakedMesh;
    TextureHandle bakedTexture;
    if (hasBakedMesh)
        bakedTexture = Assets().loadTexture("room_lightmap.png", ColorSpace::Linear, true);
    int bakeResolutionIndex = 3; // 512
    LightmapBakeSettings bakeSettings;
    bakeSettings.sunAngularRadius = 2.0f;
    bakeSettings.sampleCount = 16;
    f32 sunAzimuth = 130.0f;
    f32 sunElevation = 45.0f;
    glm::vec3 sunColor = sun->color();
    Log::info("LightmapDemo: ready, entering main loop");
    while (engine.update())
    {
        scene.update(glm::min(engine.getWindow().getDeltaTime(), 0.1f));
        engine.sky().sunAzimuth = sunAzimuth;
        engine.sky().sunElevation = sunElevation;
        engine.sky().updateSun();
        sunObject->lookAt(-engine.sky().sunDirection);
        engine.render(scene);
        ImGui::Begin("Lightmap - Cena");
        ImGui::Text("room.obj: %zu vertices, %zu triangulos", data.positions.size(),
                    data.triangleCount());
        ImGui::Text("Submeshes: %zu | UV2: %s", data.submeshes.size(),
                    data.uvs2.size() == data.positions.size() ? "valido" : "invalido");
        ImGui::Text("Bounds: %.2f x %.2f x %.2f", data.bounds.max.x - data.bounds.min.x,
                    data.bounds.max.y - data.bounds.min.y, data.bounds.max.z - data.bounds.min.z);
        ImGui::End();

        ImGui::Begin("Lightmap - Sol");
        ImGui::SliderFloat("Azimute", &sunAzimuth, 0.0f, 360.0f);
        ImGui::SliderFloat("Elevacao", &sunElevation, 2.0f, 89.0f);
        f32 intensity = sun->intensity();
        if (ImGui::SliderFloat("Intensidade", &intensity, 0.0f, 4.0f))
            sun->setIntensity(intensity);
        if (ImGui::ColorEdit3("Cor", &sunColor.x))
            sun->setColor(sunColor);
        ImGui::TextDisabled("A direcao tambem e usada no bake.");
        ImGui::End();

        ImGui::Begin("Lightmap - Sombras");
        if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        {
            int cascadeCount = static_cast<int>(shadows->count);
            if (ImGui::SliderInt("Cascatas", &cascadeCount, 1, 4))
                shadows->count = static_cast<u32>(cascadeCount);
            const u32 shadowResolutions[] = {512, 1024, 2048, 4096};
            const char* shadowResolutionNames[] = {"512", "1024", "2048", "4096"};
            int resolutionIndex = 1;
            for (int i = 0; i < 4; ++i)
                if (shadows->resolution == shadowResolutions[i])
                    resolutionIndex = i;
            if (ImGui::Combo("Resolucao", &resolutionIndex, shadowResolutionNames, 4))
                shadows->resolution = shadowResolutions[resolutionIndex];
            ImGui::SliderFloat("Distancia", &shadows->distance, 1.0f, radius * 10.0f);
            ImGui::SliderFloat("Caster extrusion", &shadows->casterExtrusion, 0.0f,
                               radius * 10.0f);
            ImGui::SliderFloat("Bias constante", &shadows->depthBiasConstant, 0.0f, 20.0f);
            ImGui::SliderFloat("Bias slope", &shadows->depthBiasSlope, 0.0f, 10.0f);
            ImGui::Checkbox("Estabilizar", &shadows->stabilize);
            ImGui::Checkbox("Blend entre cascatas", &shadows->blend);
        }
        ImGui::Checkbox("Ver cascatas (canto inf. esquerdo)", &engine.debugShowShadowCascades);
        ImGui::Checkbox("Ver atlas (canto inf. direito)", &engine.debugShowShadowAtlas);
        ImGui::TextDisabled("Use este painel para verificar acne, peter-panning e alcance.");
        ImGui::End();

        ImGui::Begin("Lightmap - Bake");
        const u32 bakeResolutions[] = {64, 128, 256, 512, 1024, 2048};
        const char* bakeResolutionNames[] = {"64", "128", "256", "512", "1024", "2048"};
        ImGui::Combo("Resolucao", &bakeResolutionIndex, bakeResolutionNames, 6);
        ImGui::SliderFloat("Bias (texels)", &bakeSettings.biasTexels, 0.0f, 12.0f, "%.1f");
        ImGui::SetItemTooltip("Distancia minima antes de um texel se auto-sombrear, contada em texels do shadow map - o bake converte para unidades de mundo sozinho, por isso serve a qualquer escala. Baixo demais gera moire, alto demais deixa luz passar por baixo de objectos finos.");
        ImGui::ColorEdit3("Ceu", &bakeSettings.ambient.x);
        ImGui::SetItemTooltip("A luz do ceu, para tudo o que o sol nao alcanca - substitui a indirecta que este bake nao simula. Pesada pela normal: o chao apanha-a toda, uma parede metade, uma face virada para baixo so o bounce.");
        ImGui::SliderFloat("Bounce do chao", &bakeSettings.ambientGround, 0.0f, 1.0f);
        ImGui::SetItemTooltip("Quanto do ceu chega a uma superficie virada para baixo, como fraccao. A zero, tudo o que aponta para o chao fica preto.");
        ImGui::SliderFloat("Raio do filtro (texels)", &bakeSettings.filterRadius, 0.0f, 4.0f);
        ImGui::SetItemTooltip("Suaviza o contorno da sombra dentro do proprio texel (PCF 3x3). 0 = compare unico, sem filtro.");
        ImGui::SliderFloat("Raio angular do sol", &bakeSettings.sunAngularRadius, 0.0f, 8.0f);
        ImGui::SetItemTooltip("Simula o sol como um disco, nao um ponto: sombras ficam mais suaves quanto mais longe do objecto que as projecta. 0 = sol pontual, sombra dura.");
        int sampleCount = static_cast<int>(bakeSettings.sampleCount);
        if (ImGui::SliderInt("Amostras", &sampleCount, 1, 64))
            bakeSettings.sampleCount = static_cast<u32>(sampleCount);
        ImGui::SetItemTooltip("Quantas vezes o bake reamostra o disco do sol. Mais amostras = penumbra mais lisa, sem custo em runtime - so demora mais a gerar.");
        if (ImGui::Button("Bake e gravar lightmap"))
        {
            const u32 bakeResolution = bakeResolutions[bakeResolutionIndex];
            const bool ok = ensureLightmapDirectory() &&
                            baker.bake(mesh, object->globalTransform(), data.bounds,
                                       -engine.sky().sunDirection, sun->color(), bakeResolution,
                                       bakeSettings) &&
                            baker.save(std::string(kLightmapDir) + "/room_lightmap.png");
            baked = ok;
            if (ok)
            {
                bakedTexture = Assets().reloadTexture("room_lightmap.png", ColorSpace::Linear, true);
                if (bakedTexture.valid())
                {
                    const Mesh* uploadedMesh = Assets().getMesh(mesh);
                    if (uploadedMesh)
                    {
                        LightmapBakePass::applyToMaterials(data.materials, uploadedMesh->colorLayout,
                                                           bakedTexture, "room_lightmap.png");
                        for (u32 slot = 0; slot < data.materials.size(); ++slot)
                            renderer->setMaterialOverride(slot, data.materials[slot]);
                    }
                    const bool meshSaved =
                        Assets().saveMesh(data, std::string(kLightmapDir) + "/room_baked.rmesh");
                    const bool materialsSaved = MaterialManager::getSingleton().save(
                        std::string(kLightmapDir) + "/room_baked.mat", data.materials);
                    if (!meshSaved || !materialsSaved)
                        Log::warning("LightmapDemo: save mesh=%d material=%d", meshSaved, materialsSaved);
                }
                Log::info("LightmapDemo: gravado em %s", RADION_ASSET_DIR "/room_lightmap.png");
            }
            else
                Log::error("LightmapDemo: bake falhou");
        }
        if (baked)
        {
            ImGui::TextDisabled("Lightmap gravado");
            const u32 native = GPU::getSingleton().nativeTextureId(bakedTexture);
            if (native != 0)
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(native)),
                             ImVec2(256.0f, 256.0f), ImVec2(0, 1), ImVec2(1, 0));
        }
        else
            ImGui::TextDisabled("Nenhum lightmap gravado");
        ImGui::End();

        engine.flip();
    }
    Log::info("LightmapDemo: window closed");
    engine.shutdown();
    return 0;
}

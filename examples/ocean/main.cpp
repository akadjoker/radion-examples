// OceanDemo - a volcano island in the middle of a Gerstner-wave ocean.
//
// The island is a Terrain built from a heightmap, same path as
// examples/terrain. The sea is an Ocean component (runtime/scene) drawn by
// OceanPass (runtime/render) - a dedicated collector, the same shape
// Grass/GrassRender already use, not a material draw through RenderList.
//
// An ordinary Engine::render(Scene&) demo: the planar reflection and the
// scene-depth copy the surface reads are the Renderer's and the ocean pass'
// own business, so there is nothing here but the scene and its panel.
#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "FileSystem.h"
#include "LensFlarePass.h"
#include "Log.h"
#include "Ocean.h"
#include "OceanRender.h"
#include "Pixmap.h"
#include "PostProcess.h"
#include "Scene.h"
#include "Sky.h"
#include "Terrain.h"
#include "VolumetricPass.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>

using namespace Radion;

namespace
{

using Json = nlohmann::json;

// ----------------------------------------------------------------- settings
//
// Same shape as EngineSettings' readSky/writeSky pair - a small read<T> that
// leaves a field alone when the key is missing, so an older file still loads.

template <typename T> void read(const Json& node, const char* key, T& value)
{
    const auto found = node.find(key);
    if (found != node.end() && !found->is_null())
        value = found->get<T>();
}

void readVec3(const Json& node, const char* key, glm::vec3& value)
{
    const auto found = node.find(key);
    if (found == node.end() || !found->is_array() || found->size() != 3)
        return;
    value = glm::vec3((*found)[0].get<f32>(), (*found)[1].get<f32>(), (*found)[2].get<f32>());
}

Json writeVec3(const glm::vec3& value)
{
    return Json::array({value.x, value.y, value.z});
}

struct OceanSettings
{
    s32 quality = static_cast<s32>(OceanQuality::ReflectionRefraction);
    f32 level = 18.0f;
    f32 steepness = 0.55f;
    f32 waveScale = 1.0f;
    f32 timeScale = 1.0f;
    OceanWave waves[kOceanMaxWaves];
    // Only the 3 longest waves feed the geometry. The mesh (3200 units /
    // 560 segments = ~5.7 world units per vertex, see build() below) cannot
    // resolve anything shorter without aliasing into a regular grid pattern -
    // the shorter waves (13/7/4m) are still authored below for whoever
    // rebuilds a denser ocean, they are just not active by default. The
    // normal map already supplies fine chop at a similar scale per pixel,
    // where aliasing is not a concern.
    u32 waveCount = 3;

    glm::vec3 shallowColor = glm::vec3(0.28f, 0.55f, 0.55f);
    glm::vec3 deepColor = glm::vec3(0.02f, 0.11f, 0.20f);
    f32 absorptionDistance = 28.0f;
    f32 roughness = 0.06f;
    f32 specularStrength = 0.6f;

    bool hasNormalMap = true;
    u32 normalOctaves = 4;
    f32 normalScale1 = 0.038f;
    f32 normalScale2 = 0.0067f;
    f32 normalStrength = 0.1f;
    f32 normalSpeed1 = 0.35f;
    f32 normalSpeed2 = 0.55f;

    bool hasFoam = true;
    f32 foamScale = 0.035f;
    f32 foamStrength = 1.0f;
    f32 foamDepth = 6.0f;
    f32 foamCrest = 0.0f;

    f32 fresnelDetail = 0.25f;
    f32 fresnelMax = 1.0f;
    f32 fresnelBias = 0.10f;
    f32 fresnelScale = 0.90f;
    f32 fresnelPower = 4.0f;
    f32 minOpacity = 0.45f;
    f32 reflectionDistortion = 0.035f;
    f32 reflectionStrength = 1.0f;
    f32 refractionStrength = 1.0f;
    f32 colorStrength = 1.0f;
    s32 debugMode = 0;

    std::string skyName = "cloudy_noon";
};

void applyToOcean(Ocean& ocean, const OceanSettings& s)
{
    ocean.setQuality(static_cast<OceanQuality>(s.quality));
    ocean.setLevel(s.level);
    ocean.setSteepness(s.steepness);
    ocean.setWaveScale(s.waveScale);
    ocean.setTimeScale(s.timeScale);
    ocean.setWaveCount(s.waveCount);
    for (u32 i = 0; i < kOceanMaxWaves; ++i)
        ocean.setWave(i, s.waves[i].direction, s.waves[i].wavelength, s.waves[i].amplitude);
    ocean.setShallowColor(s.shallowColor);
    ocean.setDeepColor(s.deepColor);
    ocean.setAbsorptionDistance(s.absorptionDistance);
    ocean.setRoughness(s.roughness);
    ocean.setSpecularStrength(s.specularStrength);
    ocean.setNormalMapEnabled(s.hasNormalMap);
    ocean.setNormalOctaves(s.normalOctaves);
    ocean.setNormalScale(s.normalScale1, s.normalScale2);
    ocean.setNormalStrength(s.normalStrength);
    ocean.setNormalSpeed(s.normalSpeed1, s.normalSpeed2);
    ocean.setFoamEnabled(s.hasFoam);
    ocean.setFoamScale(s.foamScale);
    ocean.setFoamStrength(s.foamStrength);
    ocean.setFoamDepth(s.foamDepth);
    ocean.setFoamCrest(s.foamCrest);
    ocean.setFresnelDetail(s.fresnelDetail);
    ocean.setFresnelMax(s.fresnelMax);
    ocean.setFresnelBias(s.fresnelBias);
    ocean.setFresnelScale(s.fresnelScale);
    ocean.setFresnelPower(s.fresnelPower);
    ocean.setMinOpacity(s.minOpacity);
    ocean.setReflectionDistortion(s.reflectionDistortion);
    ocean.setReflectionStrength(s.reflectionStrength);
    ocean.setRefractionStrength(s.refractionStrength);
    ocean.setColorStrength(s.colorStrength);
    ocean.setDebugMode(s.debugMode);
}

bool loadOceanSettings(const std::string& filename, OceanSettings& settings)
{
    std::ifstream file(filename);
    if (!file.is_open())
        return false;

    Json root;
    try
    {
        file >> root;
    }
    catch (const std::exception& error)
    {
        Log::error("OceanDemo: '%s' is not valid JSON: %s", filename.c_str(), error.what());
        return false;
    }

    read(root, "quality", settings.quality);
    read(root, "level", settings.level);
    read(root, "steepness", settings.steepness);
    read(root, "waveScale", settings.waveScale);
    read(root, "timeScale", settings.timeScale);
    read(root, "waveCount", settings.waveCount);
    if (const auto waves = root.find("waves"); waves != root.end() && waves->is_array())
    {
        u32 i = 0;
        for (const Json& wave : *waves)
        {
            if (i >= kOceanMaxWaves)
                break;
            read(wave, "dirX", settings.waves[i].direction.x);
            read(wave, "dirY", settings.waves[i].direction.y);
            read(wave, "wavelength", settings.waves[i].wavelength);
            read(wave, "amplitude", settings.waves[i].amplitude);
            ++i;
        }
    }
    readVec3(root, "shallowColor", settings.shallowColor);
    readVec3(root, "deepColor", settings.deepColor);
    read(root, "absorptionDistance", settings.absorptionDistance);
    read(root, "roughness", settings.roughness);
    read(root, "specularStrength", settings.specularStrength);
    read(root, "hasNormalMap", settings.hasNormalMap);
    read(root, "normalOctaves", settings.normalOctaves);
    read(root, "normalScale1", settings.normalScale1);
    read(root, "normalScale2", settings.normalScale2);
    read(root, "normalStrength", settings.normalStrength);
    read(root, "normalSpeed1", settings.normalSpeed1);
    read(root, "normalSpeed2", settings.normalSpeed2);
    read(root, "hasFoam", settings.hasFoam);
    read(root, "foamScale", settings.foamScale);
    read(root, "foamStrength", settings.foamStrength);
    read(root, "foamDepth", settings.foamDepth);
    read(root, "foamCrest", settings.foamCrest);
    read(root, "fresnelDetail", settings.fresnelDetail);
    read(root, "fresnelMax", settings.fresnelMax);
    read(root, "fresnelBias", settings.fresnelBias);
    read(root, "fresnelScale", settings.fresnelScale);
    read(root, "fresnelPower", settings.fresnelPower);
    read(root, "minOpacity", settings.minOpacity);
    read(root, "reflectionDistortion", settings.reflectionDistortion);
    read(root, "reflectionStrength", settings.reflectionStrength);
    read(root, "refractionStrength", settings.refractionStrength);
    read(root, "colorStrength", settings.colorStrength);
    read(root, "debugMode", settings.debugMode);
    read(root, "skyName", settings.skyName);
    return true;
}

bool saveOceanSettings(const std::string& filename, const OceanSettings& settings)
{
    Json root;
    root["quality"] = settings.quality;
    root["level"] = settings.level;
    root["steepness"] = settings.steepness;
    root["waveScale"] = settings.waveScale;
    root["timeScale"] = settings.timeScale;
    root["waveCount"] = settings.waveCount;
    Json waves = Json::array();
    for (u32 i = 0; i < kOceanMaxWaves; ++i)
    {
        Json wave;
        wave["dirX"] = settings.waves[i].direction.x;
        wave["dirY"] = settings.waves[i].direction.y;
        wave["wavelength"] = settings.waves[i].wavelength;
        wave["amplitude"] = settings.waves[i].amplitude;
        waves.push_back(wave);
    }
    root["waves"] = waves;
    root["shallowColor"] = writeVec3(settings.shallowColor);
    root["deepColor"] = writeVec3(settings.deepColor);
    root["absorptionDistance"] = settings.absorptionDistance;
    root["roughness"] = settings.roughness;
    root["specularStrength"] = settings.specularStrength;
    root["hasNormalMap"] = settings.hasNormalMap;
    root["normalOctaves"] = settings.normalOctaves;
    root["normalScale1"] = settings.normalScale1;
    root["normalScale2"] = settings.normalScale2;
    root["normalStrength"] = settings.normalStrength;
    root["normalSpeed1"] = settings.normalSpeed1;
    root["normalSpeed2"] = settings.normalSpeed2;
    root["hasFoam"] = settings.hasFoam;
    root["foamScale"] = settings.foamScale;
    root["foamStrength"] = settings.foamStrength;
    root["foamDepth"] = settings.foamDepth;
    root["foamCrest"] = settings.foamCrest;
    root["fresnelDetail"] = settings.fresnelDetail;
    root["fresnelMax"] = settings.fresnelMax;
    root["fresnelBias"] = settings.fresnelBias;
    root["fresnelScale"] = settings.fresnelScale;
    root["fresnelPower"] = settings.fresnelPower;
    root["minOpacity"] = settings.minOpacity;
    root["reflectionDistortion"] = settings.reflectionDistortion;
    root["reflectionStrength"] = settings.reflectionStrength;
    root["refractionStrength"] = settings.refractionStrength;
    root["colorStrength"] = settings.colorStrength;
    root["debugMode"] = settings.debugMode;
    root["skyName"] = settings.skyName;

    std::ofstream file(filename);
    if (!file.is_open())
    {
        Log::error("OceanDemo: could not write '%s'", filename.c_str());
        return false;
    }
    file << root.dump(4) << '\n';
    return true;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion OceanDemo";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/textures");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/skys");

    AssetManager& assets = Assets();

    // ---- island: heightmap terrain, same load path as examples/terrain ----
    Pixmap source;
    if (!source.load("terrain3.png"))
    {
        Log::error("OceanDemo: failed to load terrain3.png");
        return 1;
    }
    // Terrain::ChunkSpan (66) has to divide (size-1) exactly. terrain3.png is
    // 128x128; 133 = 2*66+1 keeps close to the source resolution with a clean
    // 2x2 chunk grid.
    Pixmap* heightmap = source.resize(133, 133);
    if (!heightmap || !heightmap->is_valid())
    {
        delete heightmap;
        return 1;
    }

    Scene scene;
    GameObject* terrainObject = scene.createGameObject("Terrain");
    terrainObject->setPosition(glm::vec3(0.0f, -9.0f, 0.0f));
    Terrain* terrain = terrainObject->addComponent<Terrain>();
    // cellSize*133 ~= 930 units across; heightScale 110 gives the volcano
    // real height above the default water level below.
    if (!terrain || !terrain->load(*heightmap, 7.0f, 110.0f, 5, 6.0f))
    {
        delete heightmap;
        return 1;
    }
    delete heightmap;

    SamplerDesc terrainSampler;
    terrainSampler.filter = Filter::Anisotropic;
    terrainSampler.anisotropy = 16.0f;
    terrain->material().textures[SlotAlbedo].texture =
        assets.loadTexture("terrain3.jpg", Material::colorSpaceFor(SlotAlbedo), true);
    terrain->material().textures[SlotAlbedo].sampler = assets.getSampler(terrainSampler);
    terrain->material().params.surface.x = 0.9f;

    // The detail map only modulates brightness, so it stays linear whichever
    // slot carries it. custom0.x tiles it tighter than the base UVs, custom0.y
    // is how much shows through - the two fields lit.frag's HAS_DETAIL block
    // reads. Without it the island is a stretched photo up close.
    terrain->material().textures[SlotDetail].texture =
        assets.loadTexture("detailmap3.jpg", ColorSpace::Linear, true);
    terrain->material().textures[SlotDetail].sampler = assets.getSampler(terrainSampler);
    terrain->material().params.custom0.x = 48.0f;
    terrain->material().params.custom0.y = 0.35f;

    // ---- ocean: a big flat grid around and through the island ----
    // The segment count is not a quality dial, it is a sampling rate: the
    // Gerstner sum runs PER VERTEX, so a wave shorter than a couple of quads
    // cannot be represented and beats against the grid instead - which reads
    // as a regular lattice stamped over the sea, not as waves. 3200 units over
    // 560 segments is 5.7 units a quad, about two samples across the shortest
    // wave in the default set (13 units), and the price is (561)^2 = 314k
    // vertices drawn every frame with no LOD.
    GameObject* oceanObject = scene.createGameObject("Ocean");
    Ocean* ocean = oceanObject->addComponent<Ocean>();
    if (!ocean || !ocean->build(3200.0f, 560))
    {
        Log::error("OceanDemo: ocean grid failed to build");
        return 1;
    }

    // Wavelengths coprime on purpose: multiples of one another realign
    // periodically and the repeat becomes visible.
    OceanSettings settings;
    settings.waves[0] = {glm::vec2(1.00f, 0.15f), 61.0f, 1.35f};
    settings.waves[1] = {glm::vec2(0.70f, -0.70f), 37.0f, 0.75f};
    settings.waves[2] = {glm::vec2(-0.35f, 0.94f), 23.0f, 0.40f};
    settings.waves[3] = {glm::vec2(0.90f, 0.44f), 13.0f, 0.18f};
    settings.waves[4] = {glm::vec2(-0.80f, -0.60f), 7.0f, 0.09f};
    settings.waves[5] = {glm::vec2(0.20f, 0.98f), 4.0f, 0.05f};
    applyToOcean(*ocean, settings);

    // waterbump.png and not water_normal.png: despite the name, water_normal
    // is a rough, irregular surface bump - at the scale water ripples want it
    // reads as clouds. waterbump has the rolling ripples the octave sum needs.
    ocean->setNormalMap(assets.loadTexture("water/waterbump.png", ColorSpace::Linear, true));
    ocean->setFoamTexture(assets.loadTexture("water/foam.png", ColorSpace::Linear, true));

    // ---- camera ----
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(60.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 60.0f, 260.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 20.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.5f, 6000.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    // ---- sky ----
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 55.0f;
    engine.sky().sunElevation = 38.0f;
    engine.sky().ambient = glm::vec3(0.25f, 0.28f, 0.32f);
    engine.setSkyCubemap(settings.skyName);

    const std::string settingsFile =
        files.prefPath("Radion", "Ocean") + "ocean.settings.json";
    if (loadOceanSettings(settingsFile, settings))
    {
        applyToOcean(*ocean, settings);
        engine.setSkyCubemap(settings.skyName);
    }
    const std::string engineSettingsFile =
        files.prefPath("Radion", "Ocean") + "ocean.engine.json";
    EngineSettings::load(engine, engineSettingsFile);

    f32 terrainHeight = -9.0f;
    int skyIndex = 0;
    const char* skyBaseNames[] = {"cloudy_noon", "early_morning", "evening", "morning", "stormy"};

    while (engine.update())
    {
        Platform::Window& window = engine.getWindow();
        scene.update(glm::min(window.getDeltaTime(), 0.1f));
        engine.render(scene);

        // ---- ui ----
        ImGui::Begin("Radion OceanDemo");
        ImGui::Text("%d FPS", window.getFPS());
        ImGui::Text("grelha: 561x561 (%d vertices), %.1f un./quad", 561 * 561, 3200.0f / 560.0f);

        // The passes the demo used to skip entirely, back when it drove a bare
        // ForwardPass by hand. Toggles rather than tuning: when something odd
        // shows up over the water, the first question is which pass drew it.
        if (ImGui::CollapsingHeader("Passes", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (LensFlarePass* flare = engine.lensFlare())
            {
                ImGui::Checkbox("Lens flare", &flare->enabled);
                ImGui::SameLine();
                ImGui::Checkbox("Oclusao (debug)", &flare->debugOcclusion);
            }
            if (VolumetricPass* volumetric = engine.volumetric())
                ImGui::Checkbox("Volumetrico (god rays)", &volumetric->sunEnabled);
            ImGui::Checkbox("Post-process", &engine.postProcess().enabled);
        }

        if (ImGui::CollapsingHeader("Terreno", ImGuiTreeNodeFlags_DefaultOpen))
        {
            // The island is a GameObject like any other, so raising and
            // lowering it against the sea is just its transform - no terrain
            // API needed, and the water level slider is the other half of the
            // same adjustment.
            if (ImGui::SliderFloat("Altura da ilha", &terrainHeight, -120.0f, 60.0f))
                terrainObject->setPosition(glm::vec3(0.0f, terrainHeight, 0.0f));
            ImGui::SliderFloat("Detalhe: escala", &terrain->material().params.custom0.x, 1.0f,
                               160.0f);
            ImGui::SliderFloat("Detalhe: forca", &terrain->material().params.custom0.y, 0.0f, 1.0f);
        }

        if (ImGui::CollapsingHeader("Qualidade", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const char* tiers[] = {"So ceu (sem reflexo)", "Reflexo planar",
                                   "Reflexo + refracao (absorcao)"};
            if (ImGui::Combo("Nivel", &settings.quality, tiers, 3))
                ocean->setQuality(static_cast<OceanQuality>(settings.quality));
        }

        if (ImGui::CollapsingHeader("Agua", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (ImGui::SliderFloat("Nivel da agua", &settings.level, -10.0f, 60.0f))
                ocean->setLevel(settings.level);
            if (ImGui::SliderFloat("Escarpado (Q)", &settings.steepness, 0.0f, 1.0f))
                ocean->setSteepness(settings.steepness);
            // One knob over every amplitude, so a wave set authored for a
            // lagoon can be reused on an ocean without retuning six of them.
            if (ImGui::SliderFloat("Altura das ondas", &settings.waveScale, 0.0f, 6.0f))
                ocean->setWaveScale(settings.waveScale);
            if (ImGui::SliderFloat("Escala do tempo", &settings.timeScale, 0.0f, 3.0f))
                ocean->setTimeScale(settings.timeScale);

            ImGui::SliderInt("Numero de ondas", reinterpret_cast<int*>(&settings.waveCount), 1,
                             static_cast<int>(kOceanMaxWaves));
            ocean->setWaveCount(settings.waveCount);
            for (u32 i = 0; i < settings.waveCount; ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                ImGui::Text("Onda %u", i + 1);
                bool changed = false;
                changed |= ImGui::SliderFloat2("Direccao", &settings.waves[i].direction.x, -1.0f,
                                               1.0f);
                changed |=
                    ImGui::SliderFloat("Comprimento", &settings.waves[i].wavelength, 1.0f, 120.0f);
                changed |=
                    ImGui::SliderFloat("Amplitude", &settings.waves[i].amplitude, 0.0f, 3.0f);
                if (changed)
                    ocean->setWave(i, settings.waves[i].direction, settings.waves[i].wavelength,
                                   settings.waves[i].amplitude);
                ImGui::PopID();
            }
        }

        if (ImGui::CollapsingHeader("Cor e absorcao"))
        {
            if (ImGui::ColorEdit3("Cor rasa", &settings.shallowColor.x))
                ocean->setShallowColor(settings.shallowColor);
            if (ImGui::ColorEdit3("Cor funda", &settings.deepColor.x))
                ocean->setDeepColor(settings.deepColor);
            if (ImGui::SliderFloat("Distancia de absorcao", &settings.absorptionDistance, 0.5f,
                                   40.0f))
                ocean->setAbsorptionDistance(settings.absorptionDistance);
            if (ImGui::SliderFloat("Rugosidade", &settings.roughness, 0.02f, 1.0f))
                ocean->setRoughness(settings.roughness);
            if (ImGui::SliderFloat("Forca especular", &settings.specularStrength, 0.0f, 3.0f))
                ocean->setSpecularStrength(settings.specularStrength);
            if (ImGui::SliderFloat("Fresnel: detalhe", &settings.fresnelDetail, 0.0f, 0.35f))
                ocean->setFresnelDetail(settings.fresnelDetail);
            if (ImGui::SliderFloat("Fresnel: maximo", &settings.fresnelMax, 0.0f, 1.0f))
                ocean->setFresnelMax(settings.fresnelMax);
            if (ImGui::SliderFloat("Fresnel: bias", &settings.fresnelBias, 0.0f, 1.0f))
                ocean->setFresnelBias(settings.fresnelBias);
            if (ImGui::SliderFloat("Fresnel: escala", &settings.fresnelScale, 0.0f, 2.0f))
                ocean->setFresnelScale(settings.fresnelScale);
            if (ImGui::SliderFloat("Fresnel: expoente", &settings.fresnelPower, 0.5f, 8.0f))
                ocean->setFresnelPower(settings.fresnelPower);
            if (ImGui::SliderFloat("Opacidade minima", &settings.minOpacity, 0.0f, 1.0f))
                ocean->setMinOpacity(settings.minOpacity);
            if (ImGui::SliderFloat("Distorcao do reflexo", &settings.reflectionDistortion, 0.0f,
                                   0.15f))
                ocean->setReflectionDistortion(settings.reflectionDistortion);
            if (ImGui::SliderFloat("Forca do reflexo", &settings.reflectionStrength, 0.0f, 2.0f))
                ocean->setReflectionStrength(settings.reflectionStrength);
            if (ImGui::SliderFloat("Forca da refracao", &settings.refractionStrength, 0.0f, 1.0f))
                ocean->setRefractionStrength(settings.refractionStrength);
            if (ImGui::SliderFloat("Forca da cor", &settings.colorStrength, 0.0f, 2.0f))
                ocean->setColorStrength(settings.colorStrength);
        }

        if (ImGui::CollapsingHeader("Detalhe da superficie"))
        {
            if (ImGui::Checkbox("Normal map (rugas)", &settings.hasNormalMap))
                ocean->setNormalMapEnabled(settings.hasNormalMap);
            int octaves = static_cast<int>(settings.normalOctaves);
            if (ImGui::SliderInt("Octavas", &octaves, 1, 6))
            {
                settings.normalOctaves = static_cast<u32>(octaves);
                ocean->setNormalOctaves(settings.normalOctaves);
            }
            bool normalChanged = false;
            normalChanged |= ImGui::SliderFloat("Escala 1", &settings.normalScale1, 0.01f, 1.0f);
            normalChanged |= ImGui::SliderFloat("Escala 2", &settings.normalScale2, 0.001f, 1.5f);
            normalChanged |= ImGui::SliderFloat("Forca", &settings.normalStrength, 0.0f, 2.0f);
            normalChanged |=
                ImGui::SliderFloat("Velocidade 1", &settings.normalSpeed1, -2.0f, 2.0f);
            normalChanged |=
                ImGui::SliderFloat("Velocidade 2", &settings.normalSpeed2, -2.0f, 2.0f);
            if (normalChanged)
            {
                ocean->setNormalScale(settings.normalScale1, settings.normalScale2);
                ocean->setNormalStrength(settings.normalStrength);
                ocean->setNormalSpeed(settings.normalSpeed1, settings.normalSpeed2);
            }

            if (ImGui::Checkbox("Espuma", &settings.hasFoam))
                ocean->setFoamEnabled(settings.hasFoam);
            bool foamChanged = false;
            foamChanged |= ImGui::SliderFloat("Escala da espuma", &settings.foamScale, 0.02f,
                                              0.5f);
            foamChanged |=
                ImGui::SliderFloat("Forca da espuma", &settings.foamStrength, 0.0f, 3.0f);
            foamChanged |=
                ImGui::SliderFloat("Profundidade da faixa", &settings.foamDepth, 0.1f, 10.0f);
            foamChanged |=
                ImGui::SliderFloat("Espuma na crista", &settings.foamCrest, 0.0f, 2.0f);
            if (foamChanged)
            {
                ocean->setFoamScale(settings.foamScale);
                ocean->setFoamStrength(settings.foamStrength);
                ocean->setFoamDepth(settings.foamDepth);
                ocean->setFoamCrest(settings.foamCrest);
            }
        }

        if (ImGui::CollapsingHeader("Ceu"))
        {
            if (ImGui::Combo("Ceu", &skyIndex, skyBaseNames, 5))
            {
                settings.skyName = skyBaseNames[skyIndex];
                engine.setSkyCubemap(settings.skyName);
            }
            ImGui::SliderFloat("Azimute do sol", &engine.sky().sunAzimuth, 0.0f, 360.0f);
            ImGui::SliderFloat("Elevacao do sol", &engine.sky().sunElevation, -10.0f, 89.0f);
            ImGui::SliderFloat("Forca ambiente", &engine.sky().ambientStrength, 0.0f, 4.0f,
                               "%.2f");
        }

        if (ImGui::CollapsingHeader("Debug"))
        {
            const char* modes[] = {"Normal", "Espuma",   "Especular", "Fresnel",
                                   "Reflexo", "Cor agua", "Normal"};
            if (ImGui::Combo("Modo", &settings.debugMode, modes, 7))
                ocean->setDebugMode(settings.debugMode);
        }

        if (ImGui::CollapsingHeader("Render targets (debug)"))
        {
            static f32 previewGain = 0.25f;
            ImGui::SliderFloat("Ganho HDR do preview", &previewGain, 0.02f, 1.0f, "%.2f");
            ImGui::TextDisabled("RGBA16F cru: o ganho evita clipping branco no ImGui.");

            auto drawTarget = [&](const char* label, TextureHandle texture, bool hdr)
            {
                ImGui::TextUnformatted(label);
                const u32 native = GPU::getSingleton().nativeTextureId(texture);
                if (native == 0)
                {
                    ImGui::TextDisabled("indisponivel neste modo/frame");
                    return;
                }
                const f32 gain = hdr ? previewGain : 1.0f;
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(native)),
                             ImVec2(320.0f, 180.0f), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                             ImVec4(gain, gain, gain, 1.0f));
            };

            drawTarget("Reflexo planar",
                       assets.resolveRenderTarget(hashName(kReflectionTargetName)), true);
            drawTarget("Cena copiada para refracao",
                       assets.resolveRenderTarget(hashName(kOceanSceneColorDebugTargetName)), true);
            drawTarget("Depth da refracao",
                       assets.resolveRenderTarget(hashName(kOceanSceneDepthDebugTargetName)), false);
        }

        ImGui::Separator();
        if (ImGui::Button("Guardar settings"))
        {
            saveOceanSettings(settingsFile, settings);
            EngineSettings::save(engine, engineSettingsFile);
        }
        ImGui::SameLine();
        if (ImGui::Button("Repor"))
        {
            if (loadOceanSettings(settingsFile, settings))
                applyToOcean(*ocean, settings);
            EngineSettings::load(engine, engineSettingsFile);
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

// CityDemo - the Apocalyx UrbanTactics map (city.bsx), converted by
// tools/bspx_to_mesh.py and lit here rather than in the file it came from.
//
// The .bsx ships eight baked lightmap pages of its own, and the demo can show
// either answer:
//
//   radion_demo_city                  our own lightmap - the map arrives with
//                                     no lighting at all, and the panel
//                                     unwraps it into one atlas and bakes the
//                                     sun into it, the way the Bistro does
//   radion_demo_city --bsx-lightmaps  the map's own eight pages, one material
//                                     per (texture, page)
//
// Regenerate both assets with:
//   python3 tools/bspx_to_mesh.py <city.bsx> <textures_root> \
//           assets/city/city.rmesh --no-lightmaps
//   python3 tools/bspx_to_mesh.py <city.bsx> <textures_root> \
//           assets/city_bsxlm/city.rmesh
#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "LightmapBakePass.h"
#include "LightmapUnwrapper.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Shadows.h"

#include "common.h"

#include <cstring>

using namespace Radion;

namespace
{

const char* kSettingsFile = RADION_ASSET_DIR "/city/city.settings";

// Everything the bake writes lands next to the source map, under the names the
// startup path below looks for - so the second run starts already lit.
const char* kBakedMeshFile = "city_baked.rmesh";
const char* kBakedMaterialFile = "city_baked.mat";
const char* kLightmapFile = "city_lightmap.png";

// The same map converted twice, to be able to look at both answers to the same
// question. The default arrives with no lighting in the file at all;
// `--bsx-lightmaps` loads the conversion that kept the map's own eight pages,
// one material per (texture, page).
//
// Either one can be re-lit here. The unwrap does not adapt to what the mesh
// already has - it throws it away and builds a new single-page atlas from the
// geometry, so the eight-page uv2 and the .tga bindings that went with it are
// gone the moment it runs. That is what makes the bake safe on both: by the
// time it writes its one texture, nothing is addressing eight pages any more.
struct CityVariant
{
    const char* directory;
    const char* label;
};

const CityVariant kOwnLightmap{RADION_ASSET_DIR "/city", "sem luz no ficheiro"};
const CityVariant kBsxLightmap{RADION_ASSET_DIR "/city_bsxlm", "lightmaps do .bsx (8 paginas)"};

// The map's own units are large: the ground spans about 4200 across and the
// tallest wall reaches 440. Nothing here is normalised to engine scale, so
// every distance below is derived from the bounds instead of being a constant
// that happens to suit a smaller scene.
struct CityAssets
{
    MeshData data;
    MeshHandle mesh;
    // The saved PNG, which is what the materials sample and what the panel
    // previews - deliberately not LightmapBakePass::texture(). That one is the
    // raw bake target, whose alpha is a coverage mask (0 outside every chart,
    // see the clear in LightmapBakePass::bake), so ImGui::Image blends the
    // whole gutter away and the panel behind shows through the atlas. The PNG
    // has been through save()'s dilate pass and is opaque.
    TextureHandle lightmap;
    bool baked = false;
};

bool loadCity(AssetManager& assets, FileSystem& files, CityAssets& city)
{
    // Each variant keeps its own bake next to its own source map, and only the
    // variant's directory is on the search path, so this finds the right one.
    const bool hasBaked = files.exists(kBakedMeshFile) && files.exists(kBakedMaterialFile);
    const char* meshFile = hasBaked ? kBakedMeshFile : "city.rmesh";
    const char* materialFile = hasBaked ? kBakedMaterialFile : "city.mat";

    if (!assets.importMesh(meshFile, city.data))
    {
        Log::error("CityDemo: could not load %s", meshFile);
        return false;
    }

    // MaterialManager::load() replaces the list POSITIONALLY, by the order the
    // materials appear in the file - the converter writes the .mat in the same
    // slot order it writes MATS, so the two agree.
    MaterialManager::getSingleton().load(materialFile, city.data.materials);
    assets.computeBounds(city.data);
    assets.computeSubMeshBounds(city.data);

    city.mesh = assets.createMesh(city.data);
    city.baked = hasBaked;
    if (hasBaked)
        city.lightmap = assets.loadTexture(kLightmapFile, ColorSpace::Linear, true);
    if (!city.mesh.valid())
    {
        Log::error("CityDemo: GPU upload failed for %s", meshFile);
        return false;
    }
    Log::info("CityDemo: loaded %s (%zu vertices, %zu triangles, %zu materials)", meshFile,
              city.data.positions.size(), city.data.triangleCount(), city.data.materials.size());
    return true;
}

// Where to write next to the asset that was actually loaded. FileSystem
// already turns a search-path-relative name into its real path on disk -
// resolve() is the full-path lookup, exists() is just resolve() tested for
// empty - so the output lands beside its own source instead of beside a
// directory the demo guessed at compile time.
std::string outputDirectory(const FileSystem& files, const char* sourceName)
{
    const std::string path = files.resolve(sourceName);
    const usize slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

// The bake's ambient REPLACES the engine's, it does not add to it: lit.frag
// skips `uAmbient * albedo` entirely under HAS_LIGHTMAP, because the term the
// bake already wrote into the texture stands in for it. So seeding it from the
// sky the scene is actually lit by is what makes the baked result start where
// the real-time one was, instead of jumping darker the moment Bake is pressed.
glm::vec3 skyAmbient(const SkySettings& sky)
{
    return sky.ambient * sky.ambientStrength;
}

// How many lightmap pages the mesh's uv2 is spread over. The .bsx conversion
// arrives with eight; the unwrap below collapses that to one, which is the
// only shape the baker can write.
u32 lightmapPages(const MeshData& data)
{
    u32 pages = 0;
    for (const SubMesh& submesh : data.submeshes)
        pages = glm::max(pages, submesh.lightmapPage + 1);
    return pages;
}

// The inverse of LightmapBakePass::applyToMaterials: unbinds whatever lightmap
// the materials were sampling and puts the real-time sun shadow back.
//
// Called when the mesh under them is replaced: the new uv2 addresses a
// different atlas entirely, so leaving the old texture bound would light the
// city through coordinates that no longer mean anything in it. Plain lit is
// the honest intermediate state between the unwrap and the bake.
void clearLightmap(std::vector<Material>& materials, const VertexLayout& colorLayout,
                   MeshRenderer* renderer)
{
    for (u32 slot = 0; slot < materials.size(); ++slot)
    {
        Material& material = materials[slot];
        material.flags |= MaterialReceiveShadow;
        material.textures[SlotLightmap] = MaterialTexture();
        MaterialManager::getSingleton().resolvePipeline(material, colorLayout);
        renderer->setMaterialOverride(slot, material);
    }
}

// 240 triangles: this returns in well under a frame, so unlike the Bistro's
// there is no thread and no progress bar to justify here.
bool unwrapCity(AssetManager& assets, CityAssets& city, MeshRenderer* renderer, Scene& scene,
                f32 texelsPerUnit)
{
    LightmapUnwrapSettings settings;
    // Zero is the only value that guarantees a single page, and the bake below
    // writes exactly one texture - any other value lets the atlas spill into
    // pages that would then sample black.
    settings.resolution = 0;
    // Never below the 8 iterations save()'s dilate pass grows every chart by:
    // that pass fills empty texels from their neighbours and marks them
    // covered, so colour travels one texel per iteration outwards. With less
    // gap than that between two charts, a lit one bleeds across into a
    // shadowed one, and bilinear sampling turns that into a bright rim along
    // the chart's edge - which on this map is a white line drawn exactly where
    // a wall meets the ground.
    settings.padding = 8;
    settings.texelsPerUnit = texelsPerUnit;

    MeshData unwrapped;
    if (!LightmapUnwrapper().unwrap(city.data, unwrapped, settings))
    {
        Log::error("CityDemo: lightmap UV unwrap failed");
        return false;
    }

    // The unwrap splits vertices at chart seams and rebuilds the submesh list,
    // so bounds and the GPU copy are both stale from here on.
    assets.computeBounds(unwrapped);
    assets.computeSubMeshBounds(unwrapped);
    const MeshHandle mesh = assets.createMesh(unwrapped);
    if (!mesh.valid())
    {
        Log::error("CityDemo: upload of the unwrapped mesh failed");
        return false;
    }

    city.data = std::move(unwrapped);
    city.mesh = mesh;
    renderer->setMesh(city.mesh);
    scene.rebuildStaticIndex();

    // Whatever the old mesh was lit by belonged to the old uv2, which no
    // longer exists. Drop it here, before anything renders through it.
    if (const Mesh* uploaded = assets.getMesh(city.mesh))
        clearLightmap(city.data.materials, uploaded->colorLayout, renderer);
    city.baked = false;

    Log::info("CityDemo: rebuilt UV2 (%zu vertices, %zu triangles, %zu submeshes)",
              city.data.positions.size(), city.data.triangleCount(), city.data.submeshes.size());
    return true;
}

bool bakeCity(AssetManager& assets, CityAssets& city, MeshRenderer* renderer,
              const std::string& outputDir, const glm::mat4& model, const glm::vec3& sunDirection,
              const glm::vec3& sunColor, u32 resolution, const LightmapBakeSettings& settings,
              LightmapBakePass& baker)
{
    if (city.data.uvs2.size() != city.data.positions.size())
    {
        Log::error("CityDemo: no UV2 on the mesh; unwrap before baking");
        return false;
    }

    const std::string lightmapPath = outputDir + "/" + kLightmapFile;
    Log::info("CityDemo: baking %u^2 into %s", resolution, lightmapPath.c_str());
    if (!baker.bake(city.mesh, model, city.data.bounds, sunDirection, sunColor, resolution,
                    settings) ||
        !baker.save(lightmapPath))
    {
        Log::error("CityDemo: bake failed");
        return false;
    }

    const TextureHandle lightmap = assets.reloadTexture(kLightmapFile, ColorSpace::Linear, true);
    const Mesh* uploaded = assets.getMesh(city.mesh);
    if (!lightmap.valid() || !uploaded)
    {
        Log::error("CityDemo: could not reload the baked lightmap");
        return false;
    }

    city.lightmap = lightmap;
    LightmapBakePass::applyToMaterials(city.data.materials, uploaded->colorLayout, lightmap,
                                       kLightmapFile);
    for (u32 slot = 0; slot < city.data.materials.size(); ++slot)
        renderer->setMaterialOverride(slot, city.data.materials[slot]);

    const bool meshSaved =
        assets.saveMesh(city.data, outputDir + "/" + kBakedMeshFile);
    const bool materialsSaved = MaterialManager::getSingleton().save(
        outputDir + "/" + kBakedMaterialFile, city.data.materials);
    if (!meshSaved || !materialsSaved)
        Log::warning("CityDemo: save mesh=%d material=%d", meshSaved, materialsSaved);

    city.baked = true;
    Log::info("CityDemo: lightmap written to %s", lightmapPath.c_str());
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    const CityVariant* variant = &kOwnLightmap;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--bsx-lightmaps") == 0)
            variant = &kBsxLightmap;

    Engine engine;
    EngineConfig config;
    config.title = "Radion CityDemo";
    if (!engine.initialize(config))
        return 1;
    Log::setMode(LogMode::Verbose);

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");
    files.addSearchPath(variant->directory);

    AssetManager& assets = Assets();
    CityAssets city;
    if (!loadCity(assets, files, city))
        return 1;
    const std::string outputDir = outputDirectory(files, "city.rmesh");
    Log::info("CityDemo: bake output goes to %s", outputDir.c_str());
    Log::info("CityDemo: %s", variant->label);

    Scene scene;
    GameObject* cityObject = scene.createGameObject("City");
    MeshRenderer* cityRenderer = cityObject->addComponent<MeshRenderer>(city.mesh);
    cityObject->setStatic(true);
    scene.rebuildStaticIndex();

    const glm::vec3 sceneCenter = city.data.bounds.center();
    const f32 sceneRadius = glm::max(city.data.bounds.radius(), 1.0f);

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(sceneRadius * 0.2f);
    controller->setLookButton(RIGHT);
    // Inside the streets, not above them: the map is a walled block, so a
    // camera placed at its bounding radius starts outside the geometry
    // looking at the back of a wall.
    cameraObject->setPosition(glm::vec3(sceneCenter.x, city.data.bounds.min.y + 60.0f,
                                        sceneCenter.z));
    cameraObject->lookAt(sceneCenter + glm::vec3(sceneRadius * 0.5f, 0.0f, 0.0f));
    camera->setPerspective(65.0f, 16.0f / 9.0f, 1.0f, sceneRadius * 6.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;
    engine.sky().updateSun();
    sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(sceneRadius);

    LightmapBakePass baker;
    LightmapBakeSettings bakeSettings;
    // The sun's ortho is now fitted to the geometry rather than to the scene's
    // radius, which on this wide flat map is most of the win; 8192 on top of
    // that puts a shadow texel well under a world unit, and the pass pays only
    // for its own depth texture.
    bakeSettings.shadowResolution = 8192;
    bakeSettings.sunAngularRadius = 2.0f;
    bakeSettings.sampleCount = 16;
    bakeSettings.filterRadius = 2.0f;
    bakeSettings.ambient = skyAmbient(engine.sky());
    // 0.25 texels per unit puts the single atlas page at roughly 1500 across
    // for this map's ~37M square units of surface; the atlas area grows with
    // the square of this, so it is the knob that decides whether one page is
    // still enough.
    f32 texelsPerUnit = 0.25f;
    int bakeResolutionIndex = 2; // 2048
    bool cullingEnabled = true;
    bool showLightGizmos = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isKeyPressed(KEY_G) && !ImGui::GetIO().WantCaptureKeyboard)
            showLightGizmos = !showLightGizmos;

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        // Before render(): Engine::update() clears the debug draw list at the
        // top of the frame, so anything emitted after this is dropped.
        if (showLightGizmos)
            demo::drawLightGizmos(sunObject, sun, sceneRadius);

        engine.render(scene);

        const bool hasUv2 = city.data.uvs2.size() == city.data.positions.size();

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380, 320), ImGuiCond_FirstUseEver);
        ImGui::Begin("City - Lightmap");
        ImGui::Text("%d FPS", engine.getWindow().getFPS());
        ImGui::Text("%zu vertices, %zu triangulos, %zu submeshes",
                    city.data.positions.size(), city.data.triangleCount(),
                    city.data.submeshes.size());
        ImGui::Text("raio da cena ~ %.0f un.", static_cast<double>(sceneRadius));
        const u32 pages = lightmapPages(city.data);
        ImGui::TextDisabled("origem: %s", variant->label);
        if (hasUv2)
            ImGui::TextDisabled("UV2: presente, %u pagina(s)", pages);
        else
            ImGui::TextDisabled("UV2: por gerar");
        ImGui::Separator();

        ImGui::SliderFloat("Texels por unidade", &texelsPerUnit, 0.05f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("Densidade do atlas. A area cresce com o quadrado deste valor, "
                              "por isso e ele que decide se uma pagina ainda chega.");
        if (ImGui::Button(hasUv2 ? "Descartar e reconstruir UV2" : "Gerar UV2"))
            unwrapCity(assets, city, cityRenderer, scene, texelsPerUnit);
        ImGui::SetItemTooltip("Deita fora o uv2 actual e as lightmaps que ele enderec,ava,\n"
                              "e desenrola a geometria de novo numa pagina so'.");

        ImGui::Separator();
        const u32 bakeResolutions[] = {512, 1024, 2048, 4096};
        const char* bakeResolutionNames[] = {"512", "1024", "2048", "4096"};
        ImGui::Combo("Resolucao", &bakeResolutionIndex, bakeResolutionNames, 4);
        ImGui::SliderFloat("Bias (texels)", &bakeSettings.biasTexels, 0.0f, 12.0f, "%.1f");
        ImGui::SetItemTooltip("Distancia minima antes de um texel se auto-sombrear, contada em\n"
                              "texels do shadow map - o bake converte para unidades de mundo\n"
                              "sozinho, por isso serve a qualquer escala de cena. Baixo demais\n"
                              "gera moire; alto demais descola a sombra da parede.");
        ImGui::ColorEdit3("Ceu", &bakeSettings.ambient.x);
        ImGui::SetItemTooltip("A luz do ceu, para tudo o que o sol nao alcanca. Pesada pela\n"
                              "normal: o chao apanha-a toda, uma parede metade, o tecto de um\n"
                              "alpendre nada. Substitui o ambiente do engine, nao soma - com\n"
                              "lightmap o lit.frag salta o uAmbient dele.");
        ImGui::SameLine();
        if (ImGui::SmallButton("= ceu"))
            bakeSettings.ambient = skyAmbient(engine.sky());
        ImGui::SetItemTooltip("Repoe pelo ambiente do ceu da cena, para o bake comecar\n"
                              "onde a iluminacao em tempo real estava.");
        ImGui::SliderFloat("Bounce do chao", &bakeSettings.ambientGround, 0.0f, 1.0f);
        ImGui::SetItemTooltip("Quanto do ceu chega a uma superficie virada para baixo, como\n"
                              "fraccao. A zero, tudo o que aponta para o chao fica preto.");
        ImGui::SliderFloat("Raio do filtro (texels)", &bakeSettings.filterRadius, 0.0f, 4.0f);
        ImGui::SliderFloat("Raio angular do sol", &bakeSettings.sunAngularRadius, 0.0f, 8.0f);
        int sampleCount = static_cast<int>(bakeSettings.sampleCount);
        if (ImGui::SliderInt("Amostras", &sampleCount, 1, 64))
            bakeSettings.sampleCount = static_cast<u32>(sampleCount);

        // A greyed-out button that does not say why is indistinguishable from
        // one that is broken, which is exactly how this read from the outside.
        // The baker writes a single texture, so a uv2 over more than one page
        // would send everything past the first to sample black.
        const char* blocked = !hasUv2      ? "sem uv2: gere-o primeiro"
                              : pages > 1  ? "uv2 em varias paginas: reconstrua-o primeiro"
                                           : nullptr;
        ImGui::BeginDisabled(blocked != nullptr);
        if (ImGui::Button("Bake do sol"))
        {
            // The scene's own light, not the sky's: buildRenderList() sends
            // the renderer exactly this object's forward(), so reading the sky
            // instead would agree only while the two are kept in step.
            bakeCity(assets, city, cityRenderer, outputDir, cityObject->globalTransform(),
                     sunObject->forward(), sun->color() * sun->intensity(),
                     bakeResolutions[bakeResolutionIndex], bakeSettings, baker);
        }
        ImGui::EndDisabled();
        if (blocked)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", blocked);
        }
        else
            ImGui::TextDisabled("escreve em %s", outputDir.c_str());

        if (city.baked)
        {
            ImGui::TextDisabled("Lightmap aplicado (%s)", kLightmapFile);
            const u32 native = GPU::getSingleton().nativeTextureId(city.lightmap);
            if (native != 0)
            {
                // Painted over an opaque black rectangle: the atlas has empty
                // space between charts, and ImGui blends the image, so without
                // a backing the panel reads straight through the gaps and the
                // preview looks like the UI got baked into the texture.
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                const ImVec2 size(256.0f, 256.0f);
                ImGui::GetWindowDrawList()->AddRectFilled(
                    origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(0, 0, 0, 255));
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(native)), size,
                             ImVec2(0, 1), ImVec2(1, 0));
            }
        }
        ImGui::End();

        if (Lighting* lighting = engine.lighting())
            demo::drawLightsPanel(engine, *lighting, kSettingsFile, scene, *cameraObject,
                                  sceneRadius);
        demo::drawCsmPanel(engine, kSettingsFile, sceneRadius, cullingEnabled, showLightGizmos, sun);

        engine.flip();
    }

    baker.shutdown();
    engine.shutdown();
    return 0;
}

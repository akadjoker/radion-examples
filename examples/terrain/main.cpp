#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Decals.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Forest.h"
#include "Grass.h"
#include "Light.h"
#include "Lighting.h"
#include "Input.h"
#include "Road.h"
#include "Scene.h"
#include "Terrain.h"

#include <imgui.h>

using namespace Radion;

namespace
{
// What the left mouse button paints, on top of the terrain brush that already
// raises/lowers/smooths/flattens it.
enum class ToolMode
{
    Terrain,
    Surface,
    Grass,
    Trees,
    Decals
};

enum class BrushMode
{
    Raise,
    Lower,
    Smooth,
    Flatten
};

void tooltip(const char* text)
{
    if (!ImGui::IsItemHovered())
        return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void setTerrainTexture(Material& material, MaterialSlot slot, const char* file, Wrap wrap)
{
    AssetManager& assets = Assets();
    SamplerDesc sampler;
    sampler.filter = Filter::Anisotropic;
    sampler.anisotropy = 16.0f;
    sampler.wrapU = wrap;
    sampler.wrapV = wrap;

    MaterialTexture& texture = material.textures[slot];
    texture.texture =
        assets.loadTexture(file, Material::colorSpaceFor(slot, material.flags), true);
    texture.sampler = assets.getSampler(sampler);
    texture.file = file;
    texture.source = TextureSource::Static;
}

// Each surface state wants its own images in the shared slots: four tiling
// layers for the height/slope blend, or one colour map stretched over the
// whole terrain plus a detail map for the classic state. Clamp on the
// stretched map - it is sampled through uv2, exactly 0..1 edge to edge, and
// repeat would bleed the far side into it.
void applySurfaceMode(Terrain& terrain, Terrain::SurfaceMode mode)
{
    terrain.setSurfaceMode(mode);
    Material& material = terrain.material();
    if (mode == Terrain::SurfaceMode::Classic)
    {
        setTerrainTexture(material, SlotAlbedo, "terrain-texture.jpg", Wrap::Clamp);
        setTerrainTexture(material, SlotDetail, "detailmap3.jpg", Wrap::Repeat);
        return;
    }
    setTerrainTexture(material, SlotAlbedo, "landscape/ground.jpg", Wrap::Repeat);
    setTerrainTexture(material, SlotNormal, "landscape/rock.jpg", Wrap::Repeat);
    setTerrainTexture(material, SlotSurface, "landscape/ground2.jpg", Wrap::Repeat);
    setTerrainTexture(material, SlotDetail, "landscape/darkrock.jpg", Wrap::Repeat);
}

void drawBrush(const Terrain& terrain, const glm::vec3& center, f32 radius)
{
    constexpr u32 segments = 48;
    glm::vec3 previous;
    for (u32 i = 0; i <= segments; ++i)
    {
        const f32 angle = glm::two_pi<f32>() * static_cast<f32>(i) / segments;
        glm::vec3 point(center.x + glm::cos(angle) * radius, 0.0f,
                        center.z + glm::sin(angle) * radius);
        point.y = terrain.heightAt(point.x, point.z) + 0.08f;
        if (i != 0)
            DebugDraw().line(previous, point, Color::Yellow, true);
        previous = point;
    }
}
} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Terrain";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/textures");
    files.addSearchPath(assetDirectory + "/shaders");

    Pixmap source;
    if (!source.load("terrain-edited.bmp"))
        return 1;
    // Terrain::ChunkSpan (66) has to divide (size-1) exactly - the chunk grid
    // is fixed-width now, not a load()-time choice. 265 = 4*66+1, close to
    // the old 257 and a clean 4x4 chunk grid.
    Pixmap* heightmap = source.resize(265, 265);
    if (!heightmap || !heightmap->is_valid())
    {
        delete heightmap;
        return 1;
    }

    Scene scene;
    GameObject* terrainObject = scene.createGameObject("Terrain");
    Terrain* terrain = terrainObject->addComponent<Terrain>();
    if (!terrain || !terrain->load(*heightmap, 1.0f, 38.0f, 5, 18.0f))
    {
        delete heightmap;
        return 1;
    }
    delete heightmap;

    AssetManager& assets = Assets();
    Material& terrainMaterial = terrain->material();
    applySurfaceMode(*terrain, Terrain::SurfaceMode::Layers);
    terrainMaterial.params.surface.x = 0.88f;
    terrainMaterial.params.custom0 = glm::vec4(0.16f, 0.72f, 0.10f, 0.30f);
    terrainMaterial.params.custom1 = glm::vec4(1.0f, 0.0f, 0.0f, 0.12f);
    terrainMaterial.paramsDirty = true;

    const std::string surfaceSplatPath = assetDirectory + "/textures/terrain-splat.png";
    if (!files.exists("terrain-splat.png") || !terrain->loadSurfaceSplat("terrain-splat.png"))
        terrain->createSurfaceSplat(265, 265);

    // Vegetation mask is CPU authoring data, separate from the surface splat
    // map used by lit.frag. Load the last painted PNG when it exists; only a
    // first run creates the demonstration clearings procedurally.
    const std::string vegetationMaskPath = assetDirectory + "/textures/terrain-vegetation.png";
    if (!files.exists("terrain-vegetation.png") ||
        !terrain->loadVegetationMask("terrain-vegetation.png"))
    {
        terrain->createVegetationMask(265, 265);
        terrain->paintVegetation(glm::vec3(-55.0f, 0.0f, -30.0f), 72.0f,
                                 Terrain::VegetationChannel::Grass, 1.0f);
        terrain->paintVegetation(glm::vec3(48.0f, 0.0f, 38.0f), 82.0f,
                                 Terrain::VegetationChannel::Grass, 1.0f);
        terrain->paintVegetation(glm::vec3(-82.0f, 0.0f, 66.0f), 45.0f,
                                 Terrain::VegetationChannel::Trees, 1.0f);
        terrain->paintVegetation(glm::vec3(72.0f, 0.0f, -58.0f), 54.0f,
                                 Terrain::VegetationChannel::Trees, 1.0f);
        terrain->paintVegetation(glm::vec3(72.0f, 0.0f, 60.0f), 35.0f,
                                 Terrain::VegetationChannel::Trees, 0.75f);
    }

    GameObject* grassObject = scene.createGameObject("Grass");
    Grass* grass = grassObject->addComponent<Grass>();
    if (grass->loadAtlas("grassparticle.png"))
    {
        // Regions in atlas pixels, with the weight that decides how often the
        // brush picks each: mostly dense tufts, the tall ones now and then.
        grass->addRegion(368, 64, 432, 416, 0.8f, 4.0f);
        grass->addRegion(800, 64, 448, 416, 0.8f, 4.0f);
        grass->addRegion(368, 512, 864, 416, 0.9f, 5.0f);
        grass->addRegion(1504, 48, 656, 976, 1.4f, 1.0f);
        grass->addRegion(2496, 96, 672, 928, 1.3f, 1.0f);
        grass->addRegion(160, 1056, 784, 992, 1.4f, 1.0f);
        grass->addRegion(1280, 1168, 368, 880, 1.2f, 0.6f);
        grass->addRegion(1648, 1184, 288, 864, 1.2f, 0.6f);
        grass->addRegion(2512, 1456, 496, 592, 1.0f, 0.8f);
        grass->addRegion(2192, 1520, 304, 528, 1.0f, 0.8f);
        grass->setDrawDistance(60.0f);
        grass->setSoftFringe(false);
        Terrain::VegetationSettings& generation = terrain->grassGenerationSettings();
        generation.spacing = 1.7f;
        generation.density = 0.62f;
        generation.maximumSlopeDegrees = 31.0f;
        generation.minimumScale = 0.72f;
        generation.maximumScale = 1.28f;
        generation.maximumInstances = 16000;
        terrain->generateGrass(*grass);
    }

    GameObject* forestObject = scene.createGameObject("Forest");
    Forest* forest = forestObject->addComponent<Forest>();
    forest->setBarkTexture("trees/bark.jpg", "trees/bark_normal.png");
    forest->setTwigTextures({"trees/twig.png", "trees/Branches1.png", "trees/Branches2.png"});
    // Species library, straight from the presets: one mesh alone goes back to
    // the problem a single OBJ had, where a hundred rotated copies read as a
    // hundred rotated copies. Each entry brings its own suggested leaf card.
    std::vector<const char*> speciesNames;
    {
        struct SpeciesEntry
        {
            u32 preset;
            f32 height;
            f32 weight;
            glm::vec3 bark;
            glm::vec3 leaf;
        };
        const SpeciesEntry entries[] = {
            {0, 12.0f, 3.0f, {0.32f, 0.22f, 0.14f}, {0.20f, 0.42f, 0.16f}}, // medium crown
            {4, 16.0f, 2.0f, {0.30f, 0.24f, 0.18f}, {0.28f, 0.48f, 0.22f}}, // tall trunk
            {2, 3.0f, 1.5f, {0.28f, 0.20f, 0.13f}, {0.24f, 0.44f, 0.18f}},  // shrub
        };

        for (const SpeciesEntry& entry : entries)
        {
            const TreePreset& preset = AssetManager::treePreset(entry.preset);
            const s32 index =
                forest->addSpecies(preset.params, entry.height, entry.weight, preset.twigTexture);
            if (index < 0)
                continue;

            Material& bark = forest->material(static_cast<u32>(index), 0);
            bark.params.baseColor = glm::vec4(entry.bark, 1.0f);
            bark.params.surface.x = 0.85f;
            bark.flags |= MaterialLit;

            Material& leaf = forest->material(static_cast<u32>(index), 1);
            leaf.params.baseColor = glm::vec4(entry.leaf, 1.0f);
            leaf.params.surface.x = 0.6f;
            leaf.flags |= MaterialLit;

            speciesNames.push_back(preset.name);
        }
    }
    forest->setDrawDistance(300.0f);
    forest->setScaleRange(0.8f, 1.3f);
    Terrain::VegetationSettings& treeGeneration = terrain->treeGenerationSettings();
    treeGeneration.spacing = 10.0f;
    // A tree brush covers only a handful of spacing cells. Keep enough
    // accepted candidates that a normal click visibly plants a small group;
    // the A-channel mask remains the final per-pixel density control.
    treeGeneration.density = 0.65f;
    treeGeneration.maximumSlopeDegrees = 25.0f;
    treeGeneration.minimumScale = 0.8f;
    treeGeneration.maximumScale = 1.3f;
    treeGeneration.maximumInstances = 900;
    terrain->generateTrees(*forest);

    // Placeholders: there is no decal art in the asset tree yet, and a
    // procedural mask exercises all three maps (color, normal, surface) with
    // data that agrees with itself.
    DecalSystem* decals = engine.decals();
    s32 decalBulletHole = -1;
    s32 decalScorchMark = -1;
    s32 decalCrack = -1;
    if (decals)
    {
        decalBulletHole = decals->addProcedural(DecalSystem::Procedural::BulletHole, 1u);
        decalScorchMark = decals->addProcedural(DecalSystem::Procedural::ScorchMark, 2u);
        decalCrack = decals->addProcedural(DecalSystem::Procedural::Crack, 3u);
    }

    GameObject* roadObject = scene.createGameObject("Road");
    Road* road = roadObject->addComponent<Road>();
    road->setTerrain(terrain);
    road->setSubdivisions(16);
    road->setTextureRepeat(10.0f);
    SamplerDesc roadSampler;
    roadSampler.filter = Filter::Anisotropic;
    roadSampler.anisotropy = 16.0f;
    road->material().textures[SlotAlbedo].texture =
        assets.loadTexture("road.jpg", Material::colorSpaceFor(SlotAlbedo), true);
    road->material().textures[SlotAlbedo].sampler = assets.getSampler(roadSampler);
    road->material().params.baseColor = glm::vec4(1.0f);
    road->material().params.custom1.z = 1.0f;

    const glm::vec3 initialRoadPoints[] = {
        glm::vec3(-78.0f, 0.0f, 62.0f), glm::vec3(-42.0f, 0.0f, 18.0f),
        glm::vec3(8.0f, 0.0f, 30.0f), glm::vec3(55.0f, 0.0f, -8.0f),
        glm::vec3(82.0f, 0.0f, -62.0f)};
    std::vector<GameObject*> roadPoints;
    roadPoints.reserve(16);
    for (u32 i = 0; i < 5; ++i)
    {
        GameObject* point = scene.createGameObject("Road point", roadObject);
        point->setPosition(initialRoadPoints[i]);
        road->addPoint(point, i == 2 ? 9.0f : 7.0f);
        roadPoints.push_back(point);
    }

    // The sun. The sky owns the direction - environmentForFrame() takes the
    // shading direction from this light whenever one exists, so pointing it
    // once here and never again is what froze the sun: the Sky panel moved
    // the sky and nothing under it. The loop below re-points it every frame.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    // Local lights, standing on the ground along the road. The point of them
    // here is that they are the only way to SEE whether the terrain takes
    // local light at all: it goes through lit.frag's EvaluateEntityLights()
    // like any other Lit surface, but with nothing but a sun in the scene
    // that path was never once exercised. Three colours so it is obvious
    // which is which, and each one hovering a little above the surface so its
    // falloff paints a circle on the ground instead of starting inside it.
    static const glm::vec3 kLampColors[3] = {
        {1.0f, 0.35f, 0.15f}, {0.25f, 0.55f, 1.0f}, {0.35f, 1.0f, 0.45f}};
    std::vector<GameObject*> lamps;
    for (u32 i = 0; i < 3; ++i)
    {
        const glm::vec3 spot =
            roadPoints[glm::min<usize>(i + 1, roadPoints.size() - 1)]->position();
        GameObject* object = scene.createGameObject("Lamp");
        PointLight* lamp = object->addComponent<PointLight>();
        lamp->setColor(kLampColors[i]);
        lamp->setIntensity(14.0f);
        lamp->setRange(26.0f);
        lamp->setCastShadows(true);
        object->setPosition(glm::vec3(spot.x, terrain->heightAt(spot.x, spot.z) + 5.0f, spot.z));
        lamps.push_back(object);
    }

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(45.0f);
    controller->setLookButton(MIDDLE);
    cameraObject->setPosition(glm::vec3(0.0f, 42.0f, 82.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 10.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, 700.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    ToolMode tool = ToolMode::Terrain;
    BrushMode mode = BrushMode::Raise;
    f32 brushRadius = 7.0f;
    f32 brushStrength = 9.0f;
    f32 surfaceBrushRadius = 9.0f;
    f32 surfaceBrushStrength = 3.0f;
    int surfaceLayer = static_cast<int>(Terrain::SurfaceLayer::Base);
    bool sunEnabled = true;
    bool lampsEnabled = true;
    const char* skyNames[] = {"cloudy_noon", "early_morning", "evening", "morning",
                              "stormy",      "skybox01",      "montains", "trees"};
    // Base names AssetManager::loadCubemap() resolves against - the two
    // subfolder skies live under skys/, the rest are files directly in it.
    const char* skyBaseNames[] = {"skys/cloudy_noon", "skys/early_morning", "skys/evening",
                                  "skys/morning",     "skys/stormy",       "skys/skybox01",
                                  "skys/montains",    "skys/trees"};
    int skySelected = -1;
    bool roadConform = true;
    f32 roadTurn = 0.0f;
    std::string exportStatus;
    glm::vec3 brushHit(0.0f);
    bool hasHit = false;

    // Both brushes edit mask density. Instances regenerate on mouse release,
    // avoiding a complete scatter rebuild for every pixel crossed.
    f32 grassBrushRadius = 6.0f;
    f32 vegetationBrushStrength = 2.5f;
    int treeSpecies = 0;
    f32 treeBrushRadius = 12.0f;
    bool vegetationMaskDirty = false;
    bool treeShadows = true;

    int decalKind = 0; // 0=bullet hole, 1=scorch mark, 2=crack
    f32 decalSize = 2.5f;
    f32 decalThickness = 1.0f;
    f32 decalInterval = 0.25f;
    f32 decalTimer = 0.0f;

    while (engine.update())
    {
        // The sky owns the sun; the light follows it. Without this the light
        // stays wherever it was pointed at startup and wins over the sky in
        // environmentForFrame(), so the Sky panel moves the sky and nothing
        // under it - and the cascades end up pointing a different way than
        // the shading, which is acne on every lit surface at once.
        sunObject->lookAt(-engine.sky().sunDirection);
        sun->setColor(sunEnabled ? glm::vec3(1.0f, 0.96f, 0.88f) : glm::vec3(0.0f));

        Platform::Window& window = engine.getWindow();
        int drawableWidth = 0;
        int drawableHeight = 0;
        window.getDrawableSize(drawableWidth, drawableHeight);
        const PresentationView presentation =
            computePresentation(engine.presentation(), static_cast<u32>(glm::max(1, drawableWidth)),
                                static_cast<u32>(glm::max(1, drawableHeight)));
        camera->setAspect(presentation.aspect);

        const glm::vec2 mouse = Input::getMousePosition();
        const f32 mouseX = mouse.x * drawableWidth / glm::max(1, window.getWidth());
        const f32 mouseY = mouse.y * drawableHeight / glm::max(1, window.getHeight());
        const Rect& rect = presentation.rect;
        const bool inside = mouseX >= rect.x && mouseY >= rect.y && mouseX < rect.x + rect.width &&
                            mouseY < rect.y + rect.height;
        hasHit = false;
        if (inside && !ImGui::GetIO().WantCaptureMouse)
        {
            const FloatRect viewport(static_cast<f32>(rect.x), static_cast<f32>(rect.y),
                                     static_cast<f32>(rect.width), static_cast<f32>(rect.height));
            const Ray ray = camera->rayFromMouse(mouseX, mouseY, viewport);
            hasHit = terrain->raycast(ray, brushHit);
            if (hasHit)
            {
                const f32 deltaTime = glm::min(window.getDeltaTime(), 0.1f);
                const bool painting = Input::isMouseDown(LEFT);
                const bool erasing = Input::isKeyDown(KEY_LEFT_SHIFT) ||
                                      Input::isKeyDown(KEY_RIGHT_SHIFT);

                if (tool == ToolMode::Terrain)
                {
                    drawBrush(*terrain, brushHit, brushRadius);
                    if (painting)
                    {
                        if (mode == BrushMode::Raise)
                            terrain->raise(brushHit, brushRadius, brushStrength * deltaTime);
                        else if (mode == BrushMode::Lower)
                            terrain->lower(brushHit, brushRadius, brushStrength * deltaTime);
                        else if (mode == BrushMode::Smooth)
                            terrain->smooth(brushHit, brushRadius, glm::min(1.0f, 4.0f * deltaTime));
                        else
                            terrain->flatten(brushHit, brushRadius, 0.0f,
                                             glm::min(1.0f, 4.0f * deltaTime));
                    }
                }
                else if (tool == ToolMode::Surface)
                {
                    drawBrush(*terrain, brushHit, surfaceBrushRadius);
                    if (painting)
                        terrain->paintSurface(
                            brushHit, surfaceBrushRadius,
                            static_cast<Terrain::SurfaceLayer>(surfaceLayer),
                            surfaceBrushStrength * deltaTime, erasing);
                }
                else if (tool == ToolMode::Grass)
                {
                    drawBrush(*terrain, brushHit, grassBrushRadius);
                    if (painting && grass)
                        vegetationMaskDirty |= terrain->paintVegetation(
                            brushHit, grassBrushRadius, Terrain::VegetationChannel::Grass,
                            vegetationBrushStrength * deltaTime, erasing);
                }
                else if (tool == ToolMode::Trees)
                {
                    drawBrush(*terrain, brushHit, treeBrushRadius);
                    // Trees are discrete stamps, not a spray. A short click
                    // must write a meaningful A-channel value; multiplying
                    // by deltaTime made it only a few percent dense and the
                    // deterministic scatter commonly produced no tree.
                    if (Input::isMousePressed(LEFT) && forest->speciesCount() > 0)
                    {
                        const bool changed = terrain->paintVegetation(
                            brushHit, treeBrushRadius, Terrain::VegetationChannel::Trees,
                            glm::min(1.0f, vegetationBrushStrength), erasing);
                        if (changed)
                        {
                            terrain->generateTrees(*forest);
                            vegetationMaskDirty = false;
                        }
                    }
                }
                else if (tool == ToolMode::Decals)
                {
                    drawBrush(*terrain, brushHit, decalSize * 0.5f);
                    decalTimer -= deltaTime;
                    const s32 layers[] = {decalBulletHole, decalScorchMark, decalCrack};
                    const s32 layer = layers[glm::clamp(decalKind, 0, 2)];
                    if (painting && decals && layer >= 0 && decalTimer <= 0.0f)
                    {
                        decalTimer = decalInterval;
                        const glm::vec3 normal = terrain->normalAt(brushHit.x, brushHit.z);
                        const f32 rotation =
                            static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) * glm::two_pi<f32>();
                        decals->placeOnSurface(brushHit, normal, layer, decalSize, decalThickness,
                                              rotation);
                    }
                }
            }
        }

        if (Input::isMouseReleased(LEFT) && vegetationMaskDirty)
        {
            terrain->generateGrass(*grass);
            terrain->generateTrees(*forest);
            vegetationMaskDirty = false;
        }

        scene.update(glm::min(window.getDeltaTime(), 0.1f));
        engine.render(scene);

        ImGui::Begin("Terrain");
        int toolSelected = static_cast<int>(tool);
        ImGui::RadioButton("Esculpir", &toolSelected, static_cast<int>(ToolMode::Terrain));
        ImGui::SameLine();
        ImGui::RadioButton("Pintar solo", &toolSelected, static_cast<int>(ToolMode::Surface));
        ImGui::SameLine();
        ImGui::RadioButton("Pintar erva", &toolSelected, static_cast<int>(ToolMode::Grass));
        ImGui::SameLine();
        ImGui::RadioButton("Plantar arvores", &toolSelected, static_cast<int>(ToolMode::Trees));
        ImGui::SameLine();
        ImGui::RadioButton("Decals", &toolSelected, static_cast<int>(ToolMode::Decals));
        tool = static_cast<ToolMode>(toolSelected);
        ImGui::Separator();

        if (tool == ToolMode::Terrain)
        {
            int selected = static_cast<int>(mode);
            ImGui::RadioButton("Raise", &selected, static_cast<int>(BrushMode::Raise));
            ImGui::SameLine();
            ImGui::RadioButton("Lower", &selected, static_cast<int>(BrushMode::Lower));
            ImGui::SameLine();
            ImGui::RadioButton("Smooth", &selected, static_cast<int>(BrushMode::Smooth));
            ImGui::SameLine();
            ImGui::RadioButton("Flatten 0", &selected, static_cast<int>(BrushMode::Flatten));
            mode = static_cast<BrushMode>(selected);
            ImGui::SliderFloat("Radius", &brushRadius, 1.0f, 20.0f, "%.1f");
            ImGui::SliderFloat("Strength", &brushStrength, 1.0f, 30.0f, "%.1f");
        }
        else if (tool == ToolMode::Surface)
        {
            if (terrain->surfaceMode() == Terrain::SurfaceMode::Classic)
                ImGui::TextDisabled("Modo classico: a splat nao e lida, so a textura + detail");
            ImGui::TextUnformatted("Camada visual");
            ImGui::RadioButton("Erva/base", &surfaceLayer,
                               static_cast<int>(Terrain::SurfaceLayer::Base));
            ImGui::SameLine();
            ImGui::RadioButton("Rocha", &surfaceLayer,
                               static_cast<int>(Terrain::SurfaceLayer::Rock));
            ImGui::SameLine();
            ImGui::RadioButton("Terra", &surfaceLayer,
                               static_cast<int>(Terrain::SurfaceLayer::Soil));
            ImGui::SameLine();
            ImGui::RadioButton("Altitude", &surfaceLayer,
                               static_cast<int>(Terrain::SurfaceLayer::High));
            ImGui::SliderFloat("Raio##solo", &surfaceBrushRadius, 1.0f, 40.0f, "%.1f");
            ImGui::SliderFloat("Forca##solo", &surfaceBrushStrength, 0.1f, 10.0f, "%.1f");
            ImGui::TextDisabled("Clique pinta; Shift+clique restaura a mistura automatica");
            if (ImGui::Button("Guardar splat RGBA"))
                exportStatus = terrain->saveSurfaceSplat(surfaceSplatPath.c_str())
                                   ? "Saved assets/textures/terrain-splat.png"
                                   : "Surface splat export failed";
            ImGui::SameLine();
            if (ImGui::Button("Repor mapa automatico"))
            {
                terrain->discardSurfaceSplat();
                terrain->createSurfaceSplat(265, 265);
            }
        }
        MaterialParams& params = terrain->material().params;
        bool materialChanged = false;
        bool terrainShadows = terrain->receivesShadows();
        if (ImGui::Checkbox("Recebe sombras", &terrainShadows))
            terrain->setReceiveShadows(terrainShadows);
        materialChanged |= ImGui::SliderFloat("Rugosidade", &params.surface.x, 0.04f, 1.0f, "%.2f");

        ImGui::Separator();
        ImGui::TextUnformatted("Superficie");
        int surfaceMode = static_cast<int>(terrain->surfaceMode());
        bool modeChanged = ImGui::RadioButton("Camadas", &surfaceMode,
                                              static_cast<int>(Terrain::SurfaceMode::Layers));
        tooltip("Quatro texturas misturadas por altura, declive e pela splat pintada. "
                "Slots Albedo/Normal/Surface/Detail sao as quatro camadas.");
        ImGui::SameLine();
        modeChanged |= ImGui::RadioButton("Classico", &surfaceMode,
                                          static_cast<int>(Terrain::SurfaceMode::Classic));
        tooltip("Uma textura esticada sobre o terreno inteiro (uv2) vezes um detail map "
                "repetido por cima. Sem camadas, sem splat.");
        if (modeChanged)
            applySurfaceMode(*terrain, static_cast<Terrain::SurfaceMode>(surfaceMode));

        if (terrain->surfaceMode() == Terrain::SurfaceMode::Classic)
        {
            f32 detailTiles = terrain->detailTiling();
            if (ImGui::SliderFloat("Escala do detail", &detailTiles, 1.0f, 256.0f, "%.0f"))
                terrain->setDetailTiling(detailTiles);
            tooltip("Quantas vezes o detail map se repete de ponta a ponta do terreno.");
            f32 detailAmount = terrain->detailStrength();
            if (ImGui::SliderFloat("Forca do detail", &detailAmount, 0.0f, 1.0f, "%.2f"))
                terrain->setDetailStrength(detailAmount);
            tooltip("0 deixa so a textura esticada; 1 multiplica o detail por inteiro.");
        }
        else
        {
            materialChanged |= ImGui::SliderFloat("Fim da camada baixa", &params.custom0.x,
                                                  0.01f, 0.5f, "%.2f");
            tooltip("Altura normalizada onde a camada baixa (terra) acaba.");
            materialChanged |= ImGui::SliderFloat("Inicio da camada alta", &params.custom0.y,
                                                  0.5f, 0.99f, "%.2f");
            tooltip("Altura normalizada onde a camada de altitude comeca.");
            materialChanged |= ImGui::SliderFloat("Inicio da rocha", &params.custom0.z,
                                                  0.0f, 0.8f, "%.2f");
            tooltip("Declive a partir do qual a rocha aparece.");
            materialChanged |= ImGui::SliderFloat("Fim da rocha", &params.custom0.w,
                                                  params.custom0.z + 0.001f, 1.0f, "%.2f");
            tooltip("Declive onde a rocha ja cobre tudo.");
            materialChanged |= ImGui::SliderFloat("Escala da rocha", &params.custom1.w,
                                                  0.01f, 0.5f, "%.3f");
            tooltip("Escala mundo da projeccao triplanar da rocha.");
            ImGui::Text("Splat visual: %s", terrain->surfaceSplatFile().empty()
                                               ? "editada em memoria"
                                               : terrain->surfaceSplatFile().c_str());
        }
        if (materialChanged)
            terrain->material().paramsDirty = true;

        // The sun is the only light in most terrain scenes, so this is what
        // shows the local-light path (lit.frag's EvaluateEntityLights) is
        // actually reaching the ground: turn the sun off and only the three
        // coloured pools should remain.
        ImGui::Separator();
        ImGui::Checkbox("Sol", &sunEnabled);
        ImGui::SameLine();
        if (ImGui::Checkbox("Lampadas", &lampsEnabled))
            for (GameObject* lamp : lamps)
                lamp->getComponent<PointLight>()->setActive(lampsEnabled);
        if (ImGui::Combo("Ceu (cubemap)", &skySelected, skyNames, 8))
            engine.setSkyCubemap(skyBaseNames[skySelected]);

        ImGui::Separator();
        ImGui::Text("Patches %u / %u", terrain->visiblePatchCount(), terrain->patchCount());
        ImGui::Text("Triangles %u", terrain->triangleCount());
        if (ImGui::Button("Save PNG"))
            exportStatus = terrain->saveHeightmap("terrain-edited.png") ? "Saved terrain-edited.png"
                                                                        : "PNG export failed";
        ImGui::SameLine();
        if (ImGui::Button("Save BMP"))
            exportStatus = terrain->saveHeightmap("terrain-edited.bmp") ? "Saved terrain-edited.bmp"
                                                                        : "BMP export failed";
        ImGui::SameLine();
        if (ImGui::Button("Save RAW"))
            exportStatus = terrain->saveHeightmap("terrain-edited.raw") ? "Saved terrain-edited.raw"
                                                                        : "RAW export failed";
        if (!exportStatus.empty())
            ImGui::TextUnformatted(exportStatus.c_str());
        ImGui::End();

        ImGui::Begin("Vegetacao");
        ImGui::TextDisabled("Pinta a mascara: clique adiciona, Shift+clique apaga");
        ImGui::SliderFloat("Forca do pincel", &vegetationBrushStrength, 0.1f, 8.0f, "%.1f");
        if (ImGui::Button("Guardar mascara RGBA"))
            exportStatus = terrain->saveVegetationMask(vegetationMaskPath.c_str())
                               ? "Saved assets/textures/terrain-vegetation.png"
                               : "Vegetation mask export failed";
        ImGui::SameLine();
        if (ImGui::Button("Limpar mascara toda"))
        {
            terrain->fillVegetation(Terrain::VegetationChannel::Grass, 0.0f);
            terrain->fillVegetation(Terrain::VegetationChannel::Trees, 0.0f);
            grass->clear();
            forest->clear();
        }
        if (ImGui::CollapsingHeader("Erva", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::SliderFloat("Raio##erva", &grassBrushRadius, 1.0f, 40.0f, "%.1f un.");
            if (grass)
            {
                ImGui::Text("%u tufos", grass->count());
                if (ImGui::Button("Regenerar da mascara##erva"))
                    terrain->generateGrass(*grass);
                ImGui::SameLine();
                if (ImGui::Button("Apagar canal R##erva"))
                {
                    terrain->fillVegetation(Terrain::VegetationChannel::Grass, 0.0f);
                    grass->clear();
                }
            }
        }
        if (ImGui::CollapsingHeader("Arvores", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (!speciesNames.empty())
                ImGui::Combo("Especie a editar", &treeSpecies, speciesNames.data(),
                            static_cast<int>(speciesNames.size()));
            ImGui::SliderFloat("Raio##arv", &treeBrushRadius, 4.0f, 60.0f, "%.1f un.");
            if (ImGui::Checkbox("Sombras##arv", &treeShadows))
                forest->setCastShadows(treeShadows);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("As arvores sao desenhadas OUTRA VEZ por cascata.\n"
                                  "Com 3 cascatas, o custo de geometria quadruplica.");
            f32 forestDrawDistance = forest->drawDistance();
            if (ImGui::SliderFloat("Distancia##arv", &forestDrawDistance, 50.0f, 1000.0f, "%.0f un."))
                forest->setDrawDistance(forestDrawDistance);
            ImGui::Text("%u / %u visiveis", forest->visibleCount(), forest->count());
            if (ImGui::Button("Regenerar da mascara##arv"))
                terrain->generateTrees(*forest);
            ImGui::SameLine();
            if (ImGui::Button("Apagar canal A##arv"))
            {
                terrain->fillVegetation(Terrain::VegetationChannel::Trees, 0.0f);
                forest->clear();
            }

            // ---- Species editor (ProcTree) ----
            ImGui::Separator();
            const u32 editedSpecies = static_cast<u32>(glm::clamp(
                treeSpecies, 0, static_cast<int>(forest->speciesCount()) - 1));

            static int lastEditedSpecies = -1;
            static TreeParams editing;
            static u32 randomState = 20260811u;
            if (static_cast<int>(editedSpecies) != lastEditedSpecies)
            {
                editing = forest->speciesParams(editedSpecies);
                lastEditedSpecies = static_cast<int>(editedSpecies);
            }

            bool changed = false;
            // Regenerates on release, not on every dragged pixel: a tree is
            // thousands of vertices, a full mesh rebuild per frame while
            // dragging would be the expensive way to preview it.
            auto slider = [&](const char* label, f32* v, f32 lo, f32 hi)
            {
                ImGui::SliderFloat(label, v, lo, hi);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    changed = true;
            };
            auto sliderInt = [&](const char* label, u32* v, int lo, int hi)
            {
                int value = static_cast<int>(*v);
                ImGui::SliderInt(label, &value, lo, hi);
                *v = static_cast<u32>(glm::clamp(value, lo, hi));
                if (ImGui::IsItemDeactivatedAfterEdit())
                    changed = true;
            };

            static int presetSel = 0;
            std::vector<const char*> presetNames;
            for (u32 i = 0; i < AssetManager::treePresetCount(); ++i)
                presetNames.push_back(AssetManager::treePreset(i).name);
            ImGui::Combo("Preset", &presetSel, presetNames.data(),
                        static_cast<int>(presetNames.size()));
            ImGui::SameLine();
            if (ImGui::Button("Aplicar"))
            {
                const TreePreset& preset = AssetManager::treePreset(static_cast<u32>(presetSel));
                editing = preset.params;
                forest->setSpeciesTwigTexture(editedSpecies, preset.twigTexture);
                changed = true;
            }

            if (ImGui::Button("Aleatorizar tudo", ImVec2(-1, 0)))
            {
                randomState ^= static_cast<u32>(ImGui::GetTime() * 1000.0);
                editing = AssetManager::randomTreeParams(randomState);
                changed = true;
            }
            if (ImGui::Button("So a seed", ImVec2(-1, 0)))
            {
                editing.seed = static_cast<s32>(ImGui::GetTime() * 9973.0) % 100000;
                changed = true;
            }
            {
                int seed = editing.seed;
                ImGui::SliderInt("Seed##arv", &seed, 1, 99999);
                editing.seed = seed;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    changed = true;
            }

            ImGui::TextUnformatted("O que mais muda a arvore");
            sliderInt("Levels", &editing.levels, 1, 6);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Profundidade da ramificacao.\nCada nivel DUPLICA a geometria.");
            sliderInt("Tree steps", &editing.trunkSteps, 0, 6);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Quantas vezes o tronco sobe antes de bifurcar.\n"
                                  "Alto = tronco limpo e comprido.");
            slider("Trunk length", &editing.trunkLength, 0.1f, 6.0f);
            slider("Climb rate", &editing.climbRate, 0.05f, 3.0f);
            slider("Branch factor", &editing.branchFactor, 2.0f, 4.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Angulo entre os dois ramos de cada bifurcacao.");
            slider("Drop amount", &editing.dropAmount, -1.0f, 1.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Positivo = ramos a cair (salgueiro).\n"
                                  "Negativo = a subir (conifera).");
            slider("Grow amount", &editing.growAmount, -1.0f, 1.0f);
            slider("Max radius", &editing.maxRadius, 0.01f, 0.6f);
            slider("Twig scale", &editing.twigScale, 0.02f, 2.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tamanho da folha. Quase zero = arvore sem folhas.");

            int twigTex = static_cast<int>(forest->speciesTwigTexture(editedSpecies));
            const char* twigTexNames[] = {"Fronde", "Conifera", "Folha"};
            if (ImGui::Combo("Textura da folha", &twigTex, twigTexNames, 3))
                forest->setSpeciesTwigTexture(editedSpecies, static_cast<u32>(twigTex));

            if (ImGui::CollapsingHeader("Avancado##arv"))
            {
                sliderInt("Segments", &editing.segments, 4, 16);
                slider("Branch length", &editing.initialBranchLength, 0.1f, 2.0f);
                slider("Length falloff factor", &editing.lengthFalloffFactor, 0.1f, 1.5f);
                slider("Length falloff power", &editing.lengthFalloffPower, 0.1f, 2.0f);
                slider("Clump max", &editing.clumpMax, 0.0f, 1.0f);
                slider("Clump min", &editing.clumpMin, 0.0f, 1.0f);
                slider("Sweep amount", &editing.sweepAmount, -1.0f, 1.0f);
                slider("Radius falloff", &editing.radiusFalloffRate, 0.1f, 1.0f);
                slider("Taper rate", &editing.taperRate, 0.5f, 1.2f);
                slider("Trunk kink", &editing.trunkKink, 0.0f, 0.5f);
                slider("Twist rate", &editing.twistRate, 0.0f, 30.0f);
                slider("UV multiplier", &editing.vMultiplier, 0.0f, 2.0f);
            }

            if (changed)
                forest->rebuildSpecies(editedSpecies, editing, forest->speciesHeight(editedSpecies));
        }
        if (ImGui::CollapsingHeader("Decals", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (decals)
            {
                const char* kinds[] = {"Impacto", "Queimadura", "Fenda"};
                ImGui::Combo("Tipo", &decalKind, kinds, 3);
                ImGui::SliderFloat("Tamanho##decal", &decalSize, 0.5f, 10.0f, "%.1f un.");
                ImGui::SliderFloat("Espessura##decal", &decalThickness, 0.1f, 4.0f, "%.1f un.");
                ImGui::SliderFloat("Intervalo##decal", &decalInterval, 0.05f, 1.0f, "%.2f s");
                if (Lighting* lighting = engine.lighting())
                    ImGui::Checkbox("Activos##decal", &lighting->decalsEnabled);
                ImGui::Text("%u decal(is)", decals->count());
                if (ImGui::Button("Limpar##decal"))
                    decals->clear();
            }
            else
            {
                ImGui::TextDisabled("indisponivel");
            }
        }
        ImGui::End();

        ImGui::Begin("Road");
        if (ImGui::Button("Save spline"))
            road->saveSpline("road.rroad");
        ImGui::SameLine();
        if (ImGui::Button("Load spline") && road->loadSpline("road.rroad", scene))
        {
            roadPoints.clear();
            for (usize i = 0; i < road->pointCount(); ++i)
                roadPoints.push_back(road->point(i));
        }
        ImGui::Separator();
        ImGui::SliderFloat("Turn", &roadTurn, -90.0f, 90.0f, "%.0f deg");
        if (ImGui::Button("Extrude front") && roadPoints.size() >= 2)
        {
            const glm::vec3 first = roadPoints[0]->position();
            const glm::vec3 second = roadPoints[1]->position();
            glm::vec3 direction = first - second;
            if (glm::dot(direction, direction) < 0.0001f)
                direction = glm::vec3(0.0f, 0.0f, 1.0f);
            direction = glm::angleAxis(glm::radians(roadTurn), glm::vec3(0, 1, 0)) * direction;
            GameObject* point = scene.createGameObject("Road point", roadObject);
            point->setPosition(first + glm::normalize(direction) * 24.0f);
            road->insertPoint(0, point, road->pointWidth(0));
            roadPoints.insert(roadPoints.begin(), point);
        }
        ImGui::SameLine();
        if (ImGui::Button("Extrude back") && roadPoints.size() >= 2)
        {
            const glm::vec3 previous = roadPoints[roadPoints.size() - 2]->position();
            const glm::vec3 last = roadPoints.back()->position();
            glm::vec3 direction = last - previous;
            if (glm::dot(direction, direction) < 0.0001f)
                direction = glm::vec3(0.0f, 0.0f, -1.0f);
            direction = glm::angleAxis(glm::radians(roadTurn), glm::vec3(0, 1, 0)) * direction;
            GameObject* point = scene.createGameObject("Road point", roadObject);
            point->setPosition(last + glm::normalize(direction) * 24.0f);
            road->addPoint(point, road->pointWidth(road->pointCount() - 1));
            roadPoints.push_back(point);
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Conform terrain", &roadConform))
            road->setConformTerrain(roadConform);
        for (usize i = 0; i < roadPoints.size(); ++i)
        {
            glm::vec3 position = roadPoints[i]->position();
            char label[24];
            std::snprintf(label, sizeof(label), "Point %u", static_cast<u32>(i + 1));
            if (ImGui::DragFloat3(label, &position.x, 0.25f))
                roadPoints[i]->setPosition(position);
            f32 width = road->pointWidth(i);
            std::snprintf(label, sizeof(label), "Width %u", static_cast<u32>(i + 1));
            if (ImGui::SliderFloat(label, &width, 2.0f, 14.0f, "%.1f"))
                road->setPointWidth(i, width);
        }
        ImGui::End();
        engine.flip();
    }

    engine.shutdown();
    return 0;
}

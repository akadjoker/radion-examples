#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Decals.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Landscape.h"
#include "LensFlarePass.h"
#include "Light.h"
#include "Pixmap.h"
#include "PostProcess.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

// Reads a greyscale image straight into a heightmap modifier's own data, the
// same luminance formula Terrain::load() already uses - so an image behaves
// the same way whichever of the two reads it.
bool loadHeightmap(Landscape::Modifier& modifier, const std::string& filename)
{
    Pixmap image;
    ByteArray bytes = FileSystem::getSingleton().readBinary(filename);
    if (bytes.empty() || !image.load_from_memory(bytes.data(), static_cast<u32>(bytes.size())))
        return false;

    modifier.heightmapWidth = static_cast<u32>(image.width);
    modifier.heightmapHeight = static_cast<u32>(image.height);
    modifier.heightmapData.resize(static_cast<usize>(image.width) * image.height);
    for (s32 y = 0; y < image.height; ++y)
    {
        for (s32 x = 0; x < image.width; ++x)
        {
            const Color pixel = image.get_pixel_color(static_cast<u32>(x), static_cast<u32>(y));
            const f32 luminance =
                pixel.red() * 0.299f + pixel.green() * 0.587f + pixel.blue() * 0.114f;
            modifier.heightmapData[static_cast<usize>(x) + static_cast<usize>(y) * image.width] =
                static_cast<u8>(glm::clamp(luminance * 255.0f, 0.0f, 255.0f));
        }
    }
    return true;
}

void buildModifiers(Landscape& landscape)
{
    Landscape::Modifier authored;
    authored.kind = Landscape::Modifier::Kind::Heightmap;
    authored.blend = Landscape::Modifier::Blend::Normal;
    authored.weight = 1.0f;
    authored.heightmapAmount = 1.0f;
    authored.borderFadePixels = 48.0f;
    if (loadHeightmap(authored, "Raid.png"))
    {
        // 513px wide (2^9+1, the Ogre demo format) spread over 1400 world
        // units: frequency is pixels per world unit, not the generic 1/scale
        // SetScale() gives every other modifier - the reference sets it
        // directly for this one reason.
        authored.frequency = static_cast<f32>(authored.heightmapWidth) / 1400.0f;
        landscape.modifiers.push_back(authored);
    }
}

enum class BrushMode
{
    Raise,
    Lower,
    Smooth,
    Flatten
};

void drawBrush(const Landscape& landscape, const glm::vec3& center, f32 radius)
{
    constexpr u32 segments = 48;
    glm::vec3 previous;
    for (u32 i = 0; i <= segments; ++i)
    {
        const f32 angle = glm::two_pi<f32>() * static_cast<f32>(i) / segments;
        glm::vec3 point(center.x + glm::cos(angle) * radius, 0.0f,
                        center.z + glm::sin(angle) * radius);
        point.y = landscape.heightAt(point.x, point.z) + 0.15f;
        if (i != 0)
            DebugDraw().line(previous, point, Color::Yellow, true);
        previous = point;
    }
}

void drawLandscapePanel(Landscape& landscape, LensFlarePass& lensFlare, BrushMode& brushMode,
                        f32& brushRadius, f32& brushStrength)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 620), ImGuiCond_FirstUseEver);
    ImGui::Begin("Landscape");

    if (ImGui::CollapsingHeader("Esculpir", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int mode = static_cast<int>(brushMode);
        ImGui::RadioButton("Levantar", &mode, static_cast<int>(BrushMode::Raise));
        ImGui::SameLine();
        ImGui::RadioButton("Baixar", &mode, static_cast<int>(BrushMode::Lower));
        ImGui::RadioButton("Alisar", &mode, static_cast<int>(BrushMode::Smooth));
        ImGui::SameLine();
        ImGui::RadioButton("Nivelar (0)", &mode, static_cast<int>(BrushMode::Flatten));
        brushMode = static_cast<BrushMode>(mode);
        ImGui::SliderFloat("Raio##sculpt", &brushRadius, 4.0f, 200.0f, "%.0f un.");
        ImGui::SliderFloat("Forca##sculpt", &brushStrength, 0.05f, 3.0f, "%.2f");
        ImGui::TextDisabled("Botao esquerdo pinta - so funciona onde ha modifier Heightmap.");
    }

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
    ImGui::SliderInt("Distancia (aneis)", reinterpret_cast<int*>(&config.generationRadius), 1, 16);
    ImGui::SliderFloat("Orcamento (ms)", &config.generationBudgetMs, 1.0f, 16.0f, "%.0f");
    ImGui::Checkbox("Seguir a camara", &config.centreToCamera);
    ImGui::SameLine();
    ImGui::Checkbox("Remover distantes", &config.removal);

    ImGui::Separator();
    ImGui::Text("Textura (RaidTexture.jpg + detailmap3.jpg)");
    // Single base texture (no region blend - see the HAS_NORMAL/HAS_SURFACE
    // check in LandscapeAlbedo()), with an ordinary close-up detail map on
    // top: same formula the plain Lit path uses (lit.frag's shared HAS_DETAIL
    // block), just tiled tighter than the base. custom0.x is that tile
    // multiplier, custom0.y is how much of it shows through.
    glm::vec4& detailParams = material.params.custom0;
    bool paramsChanged = false;
    paramsChanged |= ImGui::SliderFloat("Tiling do detail", &detailParams.x, 1.0f, 64.0f, "%.0fx");
    paramsChanged |= ImGui::SliderFloat("Forca do detail", &detailParams.y, 0.0f, 1.0f, "%.2f");
    if (paramsChanged)
        material.paramsDirty = true;

    ImGui::Separator();
    bool invalidate = false;
    invalidate |= ImGui::SliderFloat("Nivel do fundo", &config.bottomLevel, -200.0f, 0.0f, "%.0f");
    invalidate |= ImGui::SliderFloat("Nivel do topo", &config.topLevel, 20.0f, 600.0f, "%.0f");

    // Only one modifier in this demo (the Raid.png heightmap) - a real editor
    // would loop landscape.modifiers the way the reference's panel does.
    if (!landscape.modifiers.empty())
    {
        Landscape::Modifier& heightmap = landscape.modifiers[0];
        ImGui::Text("Modificador 0: Heightmap");
        invalidate |= ImGui::SliderFloat("Peso##hm", &heightmap.weight, 0.0f, 1.0f, "%.2f");
        invalidate |= ImGui::SliderFloat("Faixa do bordo (px)##hm", &heightmap.borderFadePixels,
                                         0.0f, 128.0f, "%.0f");
    }
    if (invalidate)
        landscape.invalidateAll();

    if (ImGui::Button("Recomecar (nova seed)"))
    {
        config.seed = (config.seed * 1103515245u + 12345u) % 100000u;
        landscape.restart();
    }

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Lens flare", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Activo##flare", &lensFlare.enabled);
        ImGui::SliderFloat("Raio de oclusao (texels)", &lensFlare.occlusionRadius, 1.0f, 16.0f,
                           "%.0f");
        ImGui::Checkbox("Debug: mostrar visibilidade em vez da textura", &lensFlare.debugOcclusion);
    }

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig engineConfig;
    engineConfig.title = "Radion Landscape";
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

    // The base does not tile: it is one placement of the whole image over
    // the heightmap's own footprint (see custom1 below), so its edge should
    // hold its border colour rather than wrap - unlike the detail map, which
    // genuinely repeats.
    SamplerDesc clampSampler = sampler;
    clampSampler.wrapU = Wrap::Clamp;
    clampSampler.wrapV = Wrap::Clamp;
    const SamplerHandle baseSampler = assets.getSampler(clampSampler);

    // Single base texture, no region blend: only SlotAlbedo and SlotDetail
    // (an ordinary close-up detail map) are bound, so LandscapeAlbedo() takes
    // its "no HAS_NORMAL/HAS_SURFACE" branch - see the comment on it in
    // lit.frag. RaidTexture.jpg IS the authored macro-texture matching
    // Raid.png's heightmap below.
    MaterialTexture& albedo = landscape->material().textures[SlotAlbedo];
    albedo.texture = assets.loadTexture("RaidTexture.jpg", ColorSpace::sRGB, true);
    albedo.sampler = baseSampler;

    MaterialTexture& detail = landscape->material().textures[SlotDetail];
    detail.texture = assets.loadTexture("detailmap3.jpg", ColorSpace::Linear, true);
    detail.sampler = terrainSampler;
    // custom0.x tiles the detail map tighter than the chunk's own [0,1] UV;
    // custom0.y is how much of it shows through - the same two fields the
    // plain Lit path's HAS_DETAIL block reads.
    landscape->material().params.custom0 = glm::vec4(24.0f, 0.5f, 0.0f, 0.0f);

    // A separate, ordinary tiled ground texture for whatever falls past
    // RaidTexture's own footprint - see the HAS_COLORMAP branch in
    // LandscapeAlbedo(). Without it, that ground would stretch RaidTexture's
    // last edge pixel over everything outside the authored patch.
    MaterialTexture& exterior = landscape->material().textures[SlotColorMap];
    exterior.texture = assets.loadTexture("base.jpg", ColorSpace::sRGB, true);
    exterior.sampler = terrainSampler;
    // custom1.xyz is the base texture's own centre/size (one non-repeating
    // placement over the 1400-unit patch, matching Raid.png's frequency
    // below); custom1.w is the exterior texture's tile scale, 1/32 - one
    // repeat every 32 world units, same as the multi-region demo used.
    landscape->material().params.custom1 = glm::vec4(0.0f, 0.0f, 1400.0f, 1.0f / 32.0f);

    landscape->config.chunkScale = 2.0f;
    landscape->config.bottomLevel = -40.0f;
    landscape->config.topLevel = 220.0f;
    // Raid.png only covers a 1400-unit square (heightAmount is 0 past its
    // border fade, so the ground there is flat sea-level) - now that the
    // exterior has its own tiled ground texture instead of a stretched edge
    // pixel, generating further out than that is fine; it just reads as flat
    // ground around the authored island rather than more of it.
    landscape->config.generationRadius = 10;
    landscape->config.seed = 3926;
    buildModifiers(*landscape);
    landscape->restart();

    // The sky owns the sun's direction: the sky draws its own disc from it,
    // the lens flare projects from it, and the light below is re-pointed at
    // it every frame in the loop. Setting the light once here instead is what
    // froze the sun - environmentForFrame() takes the shading direction from
    // this light whenever one exists, so the Sky panel moved the sky and
    // nothing under it.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setIntensity(1.0f);
    sun->setCastShadows(true);

    // The reference's own framing, not a guess: a scene radius from the
    // generation radius and chunk size, a centre a quarter of the way up
    // topLevel, and the camera parked at 0.55/0.08 of that radius out and up
    // from it - far enough back to read as a landscape, not a mountainside.
    const f32 chunkSpan =
        static_cast<f32>(Landscape::ChunkWidth - 1) * landscape->config.chunkScale;
    const glm::vec3 sceneCenter(0.0f, landscape->config.topLevel * 0.25f, 0.0f);
    const f32 sceneRadius = chunkSpan * static_cast<f32>(landscape->config.generationRadius + 1);

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(120.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(sceneCenter +
                              glm::vec3(sceneRadius * 0.55f, sceneRadius * 0.08f, 0.0f));
    cameraObject->lookAt(sceneCenter);
    camera->setPerspective(65.0f, 16.0f / 9.0f, 1.0f, sceneRadius * 3.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    LensFlarePass* lensFlare = engine.lensFlare();
    if (lensFlare)
        lensFlare->sunDistance = sceneRadius * 8.0f;

    BrushMode brushMode = BrushMode::Raise;
    f32 brushRadius = chunkSpan * 0.5f;
    f32 brushStrength = 0.5f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // The sky owns the sun; the light follows it, so shading, the shadow
        // cascades and the sky's own disc can never point different ways.
        sunObject->lookAt(-engine.sky().sunDirection);

        // Reads the depth the LAST frame wrote (see Scene::pickSurface) - it
        // works on whatever actually drew, chunks included, without
        // Landscape needing a raycast of its own.
        if (Input::isMouseDown(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const glm::vec2 mouse = Input::getMousePosition();
            glm::vec3 hit;
            glm::vec3 hitNormal;
            if (Scene::pickSurface(engine.postProcess().sceneDepth(),
                                   engine.postProcess().sceneWidth(),
                                   engine.postProcess().sceneHeight(), mouse.x, mouse.y,
                                   static_cast<u32>(glm::max(1, engine.getWindow().getWidth())),
                                   static_cast<u32>(glm::max(1, engine.getWindow().getHeight())),
                                   glm::inverse(camera->projectionMatrix()),
                                   glm::inverse(camera->viewMatrix()), hit, hitNormal))
            {
                drawBrush(*landscape, hit, brushRadius);
                switch (brushMode)
                {
                case BrushMode::Raise:
                    landscape->sculptRaise(hit, brushRadius, brushStrength * deltaTime);
                    break;
                case BrushMode::Lower:
                    landscape->sculptLower(hit, brushRadius, brushStrength * deltaTime);
                    break;
                case BrushMode::Smooth:
                    landscape->sculptSmooth(hit, brushRadius, glm::min(1.0f, 4.0f * deltaTime));
                    break;
                case BrushMode::Flatten:
                    landscape->sculptFlatten(hit, brushRadius, 0.0f,
                                             glm::min(1.0f, 4.0f * deltaTime));
                    break;
                }
            }
        }

        scene.update(deltaTime);
        engine.render(scene);

        if (lensFlare)
            drawLandscapePanel(*landscape, *lensFlare, brushMode, brushRadius, brushStrength);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

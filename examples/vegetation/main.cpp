#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Decals.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "FileSystem.h"
#include "Forest.h"
#include "Grass.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshPreview.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "Scene.h"
#include "Shadows.h"
#include "VegetationGrid.h"

#include <imgui.h>

using namespace Radion;

namespace
{

struct Props
{
    MeshHandle ground;
    MeshHandle box;
    MeshHandle step;
    MeshHandle wall;
    MeshHandle panel;
    MeshHandle sphere;
    MeshHandle column;
    MeshHandle cone;
    MeshHandle capsule;
    MeshHandle torus;
};

Props createProps()
{
    AssetManager& assets = Assets();
    Props props;
    props.ground = assets.createPlane(240.0f, 240.0f, 96, 96, 48.0f);
    props.box = assets.createBox(glm::vec3(2.0f));
    props.step = assets.createBox(glm::vec3(9.0f, 0.9f, 1.6f));
    props.wall = assets.createBox(glm::vec3(0.6f, 9.0f, 22.0f));
    props.panel = assets.createBox(glm::vec3(7.0f, 5.0f, 0.25f));
    props.sphere = assets.createSphere(1.2f, 24, 32);
    props.column = assets.createCylinder(0.9f, 14.0f, 24);
    props.cone = assets.createCone(1.6f, 4.0f, 24);
    props.capsule = assets.createCapsule(0.9f, 3.0f, 10, 24);
    props.torus = assets.createTorus(1.6f, 0.45f, 32, 16);
    return props;
}

// Released at shutdown. What the renderers hold are copies of these handles,
// not owners of them.
std::vector<Material> gMaterials;

GameObject* addProp(Scene& scene, const char* name, MeshHandle mesh, const glm::vec3& position,
                    const glm::vec3& color, f32 roughness, f32 metallic)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    object->setPosition(position);

    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;

    // A hand-built material has no pipeline and no parameter buffer yet.
    // Without these two the mesh draws with whatever program was last bound.
    MaterialManager& materials = MaterialManager::getSingleton();
    materials.resolvePipeline(material, Assets().getMesh(mesh)->colorLayout);
    materials.sync(material);

    gMaterials.push_back(material);
    renderer->setMaterialOverride(0, material);
    return object;
}

void buildProps(Scene& scene, const Props& props)
{
    const glm::vec3 stone(0.75f, 0.72f, 0.66f);
    addProp(scene, "Ground", props.ground, glm::vec3(0.0f), glm::vec3(0.62f), 0.9f, 0.0f);

    // Two colonnades running away from the camera. Long thin casters spread
    // across every cascade split are what shows acne, peter-panning and the
    // seams between cascades.
    for (u32 i = 0; i < 14; ++i)
    {
        const f32 z = 14.0f - static_cast<f32>(i) * 13.0f;
        addProp(scene, "Column", props.column, glm::vec3(-9.0f, 0.0f, z), stone, 0.75f, 0.0f);
        addProp(scene, "Column", props.column, glm::vec3(9.0f, 0.0f, z), stone, 0.75f, 0.0f);
    }

    // Walls: they catch what the columns cast, and a shadow that lands on a
    // vertical surface shows normal-offset artefacts a floor never will -
    // the offset pushes along the normal, and here the normal is sideways.
    addProp(scene, "Wall", props.wall, glm::vec3(-14.0f, 4.5f, -6.0f), stone, 0.85f, 0.0f);
    addProp(scene, "Wall", props.wall, glm::vec3(14.0f, 4.5f, -6.0f), stone, 0.85f, 0.0f);

    // A flight of steps. Stairs are the classic acne case: every tread is a
    // surface nearly parallel to the light with a riser right beside it, so
    // one bias value can never suit both.
    for (u32 i = 0; i < 10; ++i)
    {
        const f32 y = 0.45f + static_cast<f32>(i) * 0.9f;
        const f32 z = 20.0f + static_cast<f32>(i) * 1.6f;
        addProp(scene, "Step", props.step, glm::vec3(0.0f, y, z), glm::vec3(0.70f, 0.68f, 0.64f),
                0.8f, 0.0f);
    }

    // Standing panels, angled apart. Flat faces at different angles to the sun
    // are what makes the slope-scaled bias readable: the more slanted the
    // face, the more bias it needs.
    for (u32 i = 0; i < 5; ++i)
    {
        const f32 x = -22.0f + static_cast<f32>(i) * 11.0f;
        GameObject* panel = addProp(scene, "Panel", props.panel, glm::vec3(x, 2.5f, 16.0f),
                                    glm::vec3(0.66f, 0.64f, 0.45f), 0.7f, 0.0f);
        panel->setRotationDegrees(glm::vec3(0.0f, -25.0f + static_cast<f32>(i) * 12.0f, 0.0f));
    }

    addProp(scene, "Box", props.box, glm::vec3(-4.0f, 1.0f, 3.0f), glm::vec3(0.80f, 0.25f, 0.20f),
            0.55f, 0.0f);
    addProp(scene, "Box", props.box, glm::vec3(-6.5f, 1.0f, -2.0f), glm::vec3(0.25f, 0.45f, 0.80f),
            0.35f, 0.0f);
    addProp(scene, "Box", props.box, glm::vec3(5.5f, 1.0f, -4.5f), glm::vec3(0.85f, 0.70f, 0.25f),
            0.65f, 0.0f);
    addProp(scene, "Cone", props.cone, glm::vec3(-11.0f, 0.0f, 8.0f),
            glm::vec3(0.30f, 0.55f, 0.70f), 0.5f, 0.0f);
    addProp(scene, "Capsule", props.capsule, glm::vec3(11.0f, 0.9f, 8.0f),
            glm::vec3(0.70f, 0.45f, 0.55f), 0.4f, 0.0f);

    // Spheres carry the specular: roughness reads on a curve and not on a
    // flat face, and metal versus dielectric only separates on one of these.
    addProp(scene, "Sphere", props.sphere, glm::vec3(3.5f, 1.2f, 2.5f), glm::vec3(0.9f), 0.12f,
            1.0f);
    addProp(scene, "Sphere", props.sphere, glm::vec3(6.5f, 1.2f, 1.0f),
            glm::vec3(0.85f, 0.55f, 0.20f), 0.35f, 1.0f);
    addProp(scene, "Sphere", props.sphere, glm::vec3(0.0f, 1.2f, 6.0f),
            glm::vec3(0.20f, 0.65f, 0.35f), 0.80f, 0.0f);
    addProp(scene, "Torus", props.torus, glm::vec3(-2.0f, 1.8f, -6.0f),
            glm::vec3(0.55f, 0.30f, 0.75f), 0.25f, 0.0f);
}

GameObject* buildSun(Scene& scene)
{
    GameObject* object = scene.createGameObject("Sun");
    DirectionalLight* sun = object->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setIntensity(1.0f);
    sun->setCastShadows(true);
    return object;
}

// Ground-plane grass: fill the grid inside a large disc, then build the field
// from the grid. Each occupied cell gets exactly one tuft, so two blades never
// land on the same spot.
GameObject* buildGrass(Scene& scene, VegetationGrid& grid)
{
    GameObject* object = scene.createGameObject("Grass");
    Grass* grass = object->addComponent<Grass>();
    if (!grass->loadAtlas("grassparticle.png"))
        return object;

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
    grass->setDrawDistance(100.0f);
    grass->setSoftFringe(false);

    // Match the transform the grid was created with so painting is consistent.
    grid.setTransform(object->localTransform());

    const f32 radius = 118.0f;
    const f32 radiusSq = radius * radius;
    for (u32 z = 0; z < grid.depth(); ++z)
    {
        for (u32 x = 0; x < grid.width(); ++x)
        {
            const VegetationGrid::Cell* cell = grid.cell(x, z);
            if (!cell)
                continue;
            const f32 distSq =
                cell->position.x * cell->position.x + cell->position.z * cell->position.z;
            if (distSq <= radiusSq)
                grid.paintGrassAt(x, z, 0.85f + 0.3f * (rand() / static_cast<f32>(RAND_MAX)));
        }
    }

    grass->setGrid(&grid);
    grass->paintFromGrid();
    return object;
}

// Same ground plane: paint trees into the grid. The grid guarantees no overlap
// between trees or between trees and the grass that was already painted.
GameObject* buildForest(Scene& scene, VegetationGrid& grid)
{
    GameObject* object = scene.createGameObject("Forest");
    Forest* forest = object->addComponent<Forest>();

    // Bark is one shared set; twig.png is the Proctree default tuft, the other
    // two are alternate silhouettes (Branches3.png is excluded - despite the
    // name it is a whole-tree cutout, not a leaf card).
    forest->setBarkTexture("trees/bark.jpg", "trees/bark_normal.png");
    forest->setTwigTextures({"trees/twig.png", "trees/Branches1.png", "trees/Branches2.png"});

    struct SpeciesTint
    {
        u32 preset;
        f32 height;
        glm::vec3 bark;
        glm::vec3 leaf;
        u32 twigTexture;
    };
    const SpeciesTint tints[] = {
        {0, 12.0f, glm::vec3(0.32f, 0.22f, 0.14f), glm::vec3(0.20f, 0.42f, 0.16f), 0}, // oak
        {1, 14.0f, glm::vec3(0.30f, 0.24f, 0.18f), glm::vec3(0.28f, 0.48f, 0.22f), 1}, // willow
        {2, 3.0f, glm::vec3(0.28f, 0.20f, 0.13f), glm::vec3(0.24f, 0.44f, 0.18f), 0},  // shrub
    };

    for (const SpeciesTint& tint : tints)
    {
        const TreeParams& params = Assets().treePreset(tint.preset).params;
        const s32 species = forest->addSpecies(params, tint.height, 1.0f, tint.twigTexture);
        if (species < 0)
            continue;

        Material& bark = forest->material(static_cast<u32>(species), 0);
        bark.params.baseColor = glm::vec4(tint.bark, 1.0f);
        bark.params.surface.x = 0.85f;
        bark.flags |= MaterialLit;

        Material& leaf = forest->material(static_cast<u32>(species), 1);
        leaf.params.baseColor = glm::vec4(tint.leaf, 1.0f);
        leaf.params.surface.x = 0.6f;
        leaf.flags |= MaterialLit;
    }

    forest->setDrawDistance(400.0f);
    forest->setScaleRange(0.8f, 1.3f);

    // The grid was already created with the grass transform. Trees live on
    // the same object here, so the same transform applies.
    auto insideDisc = [](const glm::vec3& p, const glm::vec3& c, f32 r)
    {
        const f32 dx = p.x - c.x;
        const f32 dz = p.z - c.z;
        return (dx * dx + dz * dz) <= (r * r);
    };

    const glm::vec3 centres[] = {
        glm::vec3(0.0f, 0.0f, -60.0f),
        glm::vec3(-60.0f, 0.0f, 20.0f),
        glm::vec3(60.0f, 0.0f, 20.0f),
        glm::vec3(0.0f, 0.0f, 90.0f),
    };
    constexpr f32 radius = 45.0f;
    constexpr u32 treeSpacing = 13;

    for (u32 z = 0; z < grid.depth(); z += treeSpacing)
    {
        for (u32 x = 0; x < grid.width(); x += treeSpacing)
        {
            const VegetationGrid::Cell* cell = grid.cell(x, z);
            if (!cell)
                continue;

            // Keep the original four forest clusters.
            bool insideAny = false;
            for (const glm::vec3& centre : centres)
            {
                if (insideDisc(cell->position, centre, radius))
                {
                    insideAny = true;
                    break;
                }
            }
            if (!insideAny)
                continue;

            const u32 species = rand() % 3;
            const f32 scale = 0.8f + 0.5f * (rand() / static_cast<f32>(RAND_MAX));
            const f32 yaw = 360.0f * (rand() / static_cast<f32>(RAND_MAX));
            grid.paintTreeAt(x, z, species, scale, yaw);
        }
    }

    forest->setGrid(&grid);
    forest->paintFromGrid();
    return object;
}

std::vector<GameObject*> gLights;

void addPointLight(Scene& scene, const glm::vec3& position, f32 sceneRadius)
{
    GameObject* object = scene.createGameObject("Point light");
    PointLight* light = object->addComponent<PointLight>();
    light->setColor(glm::vec3(static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX),
                              static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX),
                              static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX)));
    light->setIntensity(6.0f);
    light->setRange(sceneRadius * 0.2f);
    light->setCastShadows(true);
    object->setPosition(position);
    gLights.push_back(object);
}

void addSpotLight(Scene& scene, const glm::vec3& position, const glm::vec3& direction,
                  f32 sceneRadius)
{
    GameObject* object = scene.createGameObject("Spot light");
    SpotLight* light = object->addComponent<SpotLight>();
    light->setColor(glm::vec3(1.0f, 0.95f, 0.85f));
    light->setIntensity(12.0f);
    light->setRange(sceneRadius * 0.7f);
    light->setAngles(15.0f, 28.0f);
    light->setCastShadows(true);
    light->setVolumetric(true);
    object->setPosition(position);
    // lookAt takes a world-space POINT, not a direction: passing the unit
    // vector straight in aimed every light at the world origin instead of
    // where the camera was looking.
    object->lookAt(position + direction);
    gLights.push_back(object);
}

void addRectLight(Scene& scene, const glm::vec3& position, const glm::vec3& direction,
                  f32 sceneRadius)
{
    GameObject* object = scene.createGameObject("Rect light");
    RectangleLight* light = object->addComponent<RectangleLight>();
    light->setColor(glm::vec3(1.0f, 0.97f, 0.92f));
    // Area lights need more: the energy spreads over the whole solid angle.
    light->setIntensity(40.0f);
    light->setRange(sceneRadius * 0.45f);
    light->setSize(sceneRadius * 0.05f, sceneRadius * 0.08f);
    light->setCastShadows(true);
    light->setVolumetric(true);
    object->setPosition(position);
    // lookAt takes a world-space POINT, not a direction: passing the unit
    // vector straight in aimed every light at the world origin instead of
    // where the camera was looking.
    object->lookAt(position + direction);
    gLights.push_back(object);
}

void drawLightsPanel(Scene& scene, GameObject& cameraObject, f32 sceneRadius)
{
    ImGui::Begin("Luzes");

    const glm::vec3 position = cameraObject.globalPosition();
    const glm::vec3 forward = cameraObject.forward();

    if (ImGui::Button("+ Point light (na camara)"))
        addPointLight(scene, position, sceneRadius);
    if (ImGui::Button("+ Spot light (na camara)"))
        addSpotLight(scene, position, forward, sceneRadius);
    if (ImGui::Button("+ Rect light (na camara)"))
        addRectLight(scene, position + forward * (sceneRadius * 0.02f), forward, sceneRadius);

    ImGui::SameLine();
    if (ImGui::Button("- Remover") && !gLights.empty())
    {
        scene.destroy(gLights.back());
        gLights.pop_back();
    }
    ImGui::SameLine();
    if (ImGui::Button("Limpar tudo"))
    {
        for (GameObject* light : gLights)
            scene.destroy(light);
        gLights.clear();
    }

    ImGui::Text("%zu luz(es) locais", gLights.size());
    ImGui::End();
}

struct GrassInfluence
{
    bool followCamera = true;
    f32 radius = 6.0f;
    f32 force = 1.0f;
};

// The reference demo's grass panel, section for section. Field names differ
// where this engine already had its own (altura is height, distMax is
// drawDistance, fringeSuave is softFringe); the values and their meaning are
// unchanged. `simular` has no counterpart: the Verlet step is not switchable
// here, so the checkbox is shown disabled rather than quietly doing nothing.
void drawGrassPanel(Grass* grass, const VegetationGrid* grid, GrassInfluence& influence)
{
    if (!grass)
        return;

    ImGui::SetNextWindowPos(ImVec2(1024, 356), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(330, 430), ImGuiCond_FirstUseEver);
    ImGui::Begin("Erva");

    ImGui::Text("%u tufos, %u regiao(oes)", grass->count(), grass->regionCount());
    if (grid)
        ImGui::Text("Grid: %ux%u (%u ocupadas)", grid->width(), grid->depth(),
                    grid->occupiedCount());
    if (ImGui::Button("Limpar erva", ImVec2(-1, 0)))
        grass->clear();

    ImGui::Separator();
    f32 height = grass->height();
    if (ImGui::SliderFloat("Altura", &height, 0.1f, 5.0f))
        grass->setHeight(height);
    f32 width = grass->width();
    if (ImGui::SliderFloat("Largura", &width, 0.1f, 3.0f))
        grass->setWidth(width);
    f32 wind = grass->wind();
    if (ImGui::SliderFloat("Vento", &wind, 0.0f, 4.0f))
        grass->setWind(wind);
    f32 drawDistance = grass->drawDistance();
    if (ImGui::SliderFloat("Distancia max", &drawDistance, 10.0f, 400.0f))
        grass->setDrawDistance(drawDistance);

    bool softFringe = grass->softFringe();
    if (ImGui::Checkbox("Contorno misturado (2a passagem)", &softFringe))
        grass->setSoftFringe(softFringe);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Desligado = alpha test puro, com o degrau binario no\n"
                          "contorno das folhas. E' a comparacao que interessa.");
    f32 alphaCut = grass->alphaCut();
    if (ImGui::SliderFloat("Corte do alfa", &alphaCut, 0.05f, 0.9f))
        grass->setAlphaCut(alphaCut);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Baixo deixa passar as pontas finas mas tambem o halo\n"
                          "da textura. Alto come as pontas e a erva rareia.");

    ImGui::Separator();
    ImGui::TextUnformatted("Simulacao (Verlet, como o SpringComponent)");
    ImGui::BeginDisabled();
    bool simulate = true;
    ImGui::Checkbox("Simular", &simulate);
    ImGui::EndDisabled();
    ImGui::TextDisabled("(sempre ligada neste engine)");
    ImGui::TextWrapped("Desligada, a erva volta a ser uma funcao do tempo: sem "
                       "memoria, logo sem inercia. Ligada, cada tufo guarda a "
                       "ponta actual e a anterior e ganha massa.");
    f32 stiffness = grass->stiffness();
    if (ImGui::SliderFloat("Rigidez", &stiffness, 1.0f, 60.0f))
        grass->setStiffness(stiffness);
    f32 drag = grass->drag();
    if (ImGui::SliderFloat("Arrasto", &drag, 0.0f, 0.6f))
        grass->setDrag(drag);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Baixo = oscila muito tempo depois do empurrao.\n"
                          "Alto = para logo.");

    ImGui::Separator();
    ImGui::TextUnformatted("Influenciadores (centro, raio, forca)");
    ImGui::TextWrapped("BOTAO DO MEIO afasta a erva onde o rato aponta, pelo "
                       "mesmo pick por depth dos decals.");
    ImGui::Checkbox("A camara tambem afasta", &influence.followCamera);
    ImGui::SliderFloat("Raio", &influence.radius, 0.5f, 20.0f);
    ImGui::SliderFloat("Forca", &influence.force, 0.0f, 300.0f);
    ImGui::Text("%u activo(s)", grass->influencerCount());

    ImGui::Separator();
    f32 cameraBend = grass->cameraBend();
    if (ImGui::SliderFloat("Bend para a camara", &cameraBend, 0.0f, 1.5f))
        grass->setCameraBend(cameraBend);
    ImGui::TextWrapped("Poe a 0 e olha de cima para baixo: os tufos esfumam-se, "
                       "porque um quad vertical visto a pique e' uma folha de "
                       "papel de perfil.");

    ImGui::End();
}

void drawDecalPanel(DecalSystem* decals, int& kind, f32& size, f32& thickness)
{
    if (!decals)
        return;

    ImGui::SetNextWindowPos(ImVec2(1024, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(330, 300), ImGuiCond_FirstUseEver);
    ImGui::Begin("Decals");

    ImGui::TextWrapped("BOTAO ESQUERDO cola onde o rato aponta, pelo pick por "
                       "depth: acerta no que esta MESMO desenhado.");
    const char* kinds[] = {"Impacto", "Queimadura", "Fenda"};
    ImGui::Combo("Tipo", &kind, kinds, 3);
    ImGui::SliderFloat("Tamanho", &size, 0.2f, 10.0f, "%.2f un.");
    ImGui::TextWrapped("Numa superficie MUITO CURVA (a capsula, o toro) um decal "
                       "grande quase desaparece: a caixa apanha normais que ja "
                       "apontam para o lado, e o fade por inclinacao corta-as. "
                       "Baixa o tamanho para baixo do raio da peca, ou baixa o "
                       "expoente do fade.");
    ImGui::SliderFloat("Espessura", &thickness, 0.1f, 4.0f, "%.2f un.");

    ImGui::Separator();
    ImGui::SliderFloat("Opacidade global", &decals->globalOpacity, 0.0f, 1.0f);
    ImGui::SliderFloat("Forca do normal", &decals->normalStrengthScale, 0.0f, 3.0f);
    bool overrideSlope = decals->slopePowerOverride >= 0.0f;
    if (ImGui::Checkbox("Forcar expoente do fade", &overrideSlope))
        decals->slopePowerOverride = overrideSlope ? 8.0f : -1.0f;
    if (overrideSlope)
    {
        ImGui::SliderFloat("Expoente", &decals->slopePowerOverride, 0.0f, 16.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("0 desliga o fade: o decal aparece em toda a caixa,\n"
                              "incluindo esticado pelas paredes que ela apanha.\n"
                              "E' esse o artefacto que o fade existe para evitar.");
    }

    ImGui::Separator();
    ImGui::Text("%u decal(is), %u camada(s)", decals->count(), decals->layerCount());
    if (ImGui::Button("Limpar", ImVec2(-1, 0)))
        decals->clear();

    ImGui::End();
}

// The reference demo's tree panel, section for section. Two things it has that
// this engine does not yet: the wind and the impostors both live in the
// reference's dedicated tree pipeline, which Forest does not have - it draws
// through the generic mesh path. Those controls are shown disabled rather than
// silently doing nothing. See docs/reference/notes/ARVORES_PORT_PENDENTE.md.
void drawTreePanel(Forest* forest, MeshPreview& preview, int& species, f32& previewYaw,
                   f32& brushRadius, int& brushDensity)
{
    if (!forest)
        return;

    ImGui::SetNextWindowPos(ImVec2(8, 620), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(400, 700), ImGuiCond_FirstUseEver);
    ImGui::Begin("Arvores (ProcTree)");

    ImGui::Text("%u arvores, %u visiveis, %u especies", forest->count(), forest->visibleCount(),
                forest->speciesCount());

    // The cost that decides whether this runs at all, and it is not obvious by
    // eye - the reference shows it live for the same reason.
    const int speciesCount = static_cast<int>(forest->speciesCount());
    ImGui::SliderFloat("Raio do pincel", &brushRadius, 1.0f, 60.0f);
    ImGui::SliderInt("Arvores por clique", &brushDensity, 1, 30);
    if (ImGui::Button("Limpar arvores", ImVec2(-1, 0)))
        forest->clear();

    ImGui::Separator();
    bool shadows = forest->castsShadows();
    if (ImGui::Checkbox("Lanca sombra", &shadows))
        forest->setCastShadows(shadows);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("As arvores sao desenhadas OUTRA VEZ por cascata.\n"
                          "Com 3 cascatas, o custo de geometria quadruplica.");
    f32 drawDistance = forest->drawDistance();
    if (ImGui::SliderFloat("Distancia max", &drawDistance, 50.0f, 2000.0f))
        forest->setDrawDistance(drawDistance);

    f32 wind = forest->wind();
    if (ImGui::SliderFloat("Vento", &wind, 0.0f, 4.0f))
        forest->setWind(wind);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("So as FOLHAS balancam: o tronco e rigido e a base\n"
                          "esta presa no chao. Aplicar vento ao tronco daria\n"
                          "uma arvore de borracha.");
    f32 treeAlphaCut = forest->alphaCut();
    if (ImGui::SliderFloat("Corte do alfa (folhas)", &treeAlphaCut, 0.05f, 0.9f))
        forest->setAlphaCut(treeAlphaCut);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Baixo deixa passar as pontas finas mas tambem o\n"
                          "halo da textura. Alto come as folhas.");
    f32 bumpForce = forest->barkBumpForce();
    if (ImGui::SliderFloat("Relevo da casca", &bumpForce, 0.0f, 3.0f))
        forest->setBarkBumpForce(bumpForce);

    ImGui::Separator();
    bool impostors = forest->impostorsEnabled();
    if (ImGui::Checkbox("Impostores", &impostors))
        forest->setImpostorsEnabled(impostors);
    ImGui::SameLine();
    ImGui::Text("(%u desenhados)", forest->impostorsVisible());
    f32 swapDistance = forest->swapDistance();
    if (ImGui::SliderFloat("Troca malha->quad", &swapDistance, 20.0f, 600.0f))
        forest->setSwapDistance(swapDistance);
    f32 swapBand = forest->swapBand();
    if (ImGui::SliderFloat("Banda da troca", &swapBand, 0.0f, 60.0f))
        forest->setSwapBand(swapBand);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Zero = corte seco, a arvore muda num frame.\n"
                          "Na banda desenham-se as duas e o impostor entra\n"
                          "por cima com alfa.");
    ImGui::TextWrapped("Guardam cor E NORMAIS por angulo. Sem as normais as "
                       "arvores ao longe ficavam congeladas na luz do momento "
                       "da captura -- roda o sol para ver.");

    ImGui::Separator();
    if (speciesCount == 0)
    {
        ImGui::End();
        return;
    }
    ImGui::SliderInt("Especie a editar", &species, 0, speciesCount - 1);
    const u32 edited = static_cast<u32>(glm::clamp(species, 0, speciesCount - 1));

    // A species on its own in an offscreen target. Without it, changing one of
    // twenty parameters meant travelling to a real tree in the scene to see
    // what it did.
    const u32 texture = preview.textureId();
    if (texture != 0)
    {
        // V flipped: the target is bottom-up, ImGui is not.
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(texture)),
                     ImVec2(150.0f, 200.0f), ImVec2(0, 1), ImVec2(1, 0));
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted("Preview");
        ImGui::SliderFloat("##ang", &previewYaw, 0.0f, 6.2831853f, "%.1f rad");
        ImGui::EndGroup();
    }

    static int lastEdited = -1;
    static TreeParams editing;
    static u32 randomState = 20260811u;
    if (static_cast<int>(edited) != lastEdited)
    {
        editing = forest->speciesParams(edited);
        lastEdited = static_cast<int>(edited);
    }

    bool changed = false;
    // Regenerates on RELEASE, not on every dragged pixel: a tree is thousands
    // of vertices and a full mesh rebuild.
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

    ImGui::Separator();
    static int presetSel = 0;
    std::vector<const char*> presetNames;
    for (u32 i = 0; i < AssetManager::treePresetCount(); ++i)
        presetNames.push_back(AssetManager::treePreset(i).name);
    ImGui::Combo("Preset", &presetSel, presetNames.data(), static_cast<int>(presetNames.size()));
    ImGui::SameLine();
    if (ImGui::Button("Aplicar"))
    {
        const TreePreset& preset = AssetManager::treePreset(static_cast<u32>(presetSel));
        editing = preset.params;
        forest->setSpeciesTwigTexture(edited, preset.twigTexture);
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Presets afinados a mao.\nO proctree.js original nao traz nenhum.");

    if (ImGui::Button("Aleatorizar tudo", ImVec2(-1, 0)))
    {
        randomState ^= static_cast<u32>(ImGui::GetTime() * 1000.0);
        editing = AssetManager::randomTreeParams(randomState);
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Bandas curadas por parametro, nao o intervalo todo\n"
                          "dos sliders -- uniforme daria lixo quase sempre.");
    if (ImGui::Button("So a seed", ImVec2(-1, 0)))
    {
        editing.seed = static_cast<s32>(ImGui::GetTime() * 9973.0) % 100000;
        changed = true;
    }
    {
        int seed = editing.seed;
        ImGui::SliderInt("Seed", &seed, 1, 99999);
        editing.seed = seed;
        if (ImGui::IsItemDeactivatedAfterEdit())
            changed = true;
    }

    ImGui::Separator();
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

    int twigTexture = static_cast<int>(forest->speciesTwigTexture(edited));
    const char* twigNames[] = {"Fronde", "Conifera", "Folha"};
    if (ImGui::Combo("Textura da folha", &twigTexture, twigNames, 3))
        forest->setSpeciesTwigTexture(edited, static_cast<u32>(twigTexture));

    if (ImGui::CollapsingHeader("Avancado"))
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
        forest->rebuildSpecies(edited, editing, forest->speciesHeight(edited));

    ImGui::End();
}

void drawCsmPanel(Engine& engine, const std::string& settingsFile, f32 sceneRadius, int& debugMode,
                  bool& showMaps, bool& showGizmos, bool& sunEnabled, bool& cullingEnabled)
{
    CascadeShadowSettings* settings = engine.cascadeSettings();
    Lighting* lighting = engine.lighting();
    if (!settings || !lighting)
        return;

    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(330, 300), ImGuiCond_FirstUseEver);
    ImGui::Begin("CSM (sol)");

    ImGui::Text("%d fps  |  raio da cena ~ %.0f un.", engine.getWindow().getFPS(),
                static_cast<double>(sceneRadius));
    ImGui::Separator();

    SkySettings& sky = engine.sky();
    if (ImGui::CollapsingHeader("Sol", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Sol ligado (luz + shadow map)", &sunEnabled);
        ImGui::SliderFloat("Azimute", &sky.sunAzimuth, 0.0f, 360.0f);
        ImGui::SliderFloat("Elevacao", &sky.sunElevation, 2.0f, 89.0f);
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
        ImGui::SliderFloat("Lambda (log<->uniforme)", &settings->lambda, 0.0f, 1.0f);
        ImGui::SliderFloat("Far das sombras", &settings->distance, 20.0f, sceneRadius * 2.5f);
        ImGui::SliderFloat("Extrude do near", &settings->casterExtrusion, 0.0f, sceneRadius * 3.0f);
        ImGui::Checkbox("Estabilizar (esfera + snap a texel)", &settings->stabilize);

        ShadowAtlasSettings& atlas = lighting->atlasSettings();
        ImGui::SliderFloat("Prioridade das volumetricas", &atlas.volumetricPriority, 1.0f, 16.0f);
        ImGui::SliderFloat("Prioridade das point", &atlas.pointPriority, 1.0f, 8.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Uma point light precisa de SEIS faces de cubo,\n"
                              "cada uma a cobrir 90 graus com 'tile' texels.\n"
                              "A resolucao angular e muito pior que a de uma\n"
                              "spot com o mesmo tile -- por isso deformam antes.");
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
            ImGui::TextDisabled("uma point ocupa 6 tiles lado a lado");
            ImGui::Text("atlas: %u tiles, %u luz(es) sem tile", lighting->tilesUsed(),
                        lighting->lightsWithoutTile());
        }
        ImGui::Checkbox("Blend entre cascatas", &settings->blend);

        // "Mais qualidade na cascata perto" mede-se em TEXELS POR UNIDADE DE
        // MUNDO: resolucao a dividir pela area que a cascata cobre. E' isto
        // que decide o serrilhado, e nao a resolucao sozinha.
        ImGui::Separator();
        ImGui::TextDisabled("qualidade por cascata (texels por unidade):");
        for (u32 c = 0; c < settings->count; ++c)
        {
            const f32 ext = engine.cascadeHalfExtent(c) * 2.0f;
            const f32 tpu = (ext > 0.001f) ? static_cast<f32>(settings->resolution) / ext : 0.0f;
            const ImVec4 cor = (tpu > 20.0f)  ? ImVec4(0.5f, 0.9f, 0.5f, 1)
                               : (tpu > 6.0f) ? ImVec4(0.9f, 0.8f, 0.4f, 1)
                                              : ImVec4(0.9f, 0.45f, 0.35f, 1);
            ImGui::TextColored(cor, "  %u: cobre %6.1f un  ->  %5.1f tex/un", c,
                               static_cast<double>(ext), static_cast<double>(tpu));
        }
        ImGui::TextDisabled("abaixo de ~6 tex/un o serrilhado ve-se sempre");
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
        const char* modes[] = {"Normal", "Indice de cascata", "So o factor de sombra", "Normais",
                               "Sem albedo"};
        if (ImGui::Combo("Modo debug", &debugMode, modes, 5))
            lighting->debugMode = static_cast<LightingDebugMode>(debugMode);
        ImGui::BeginDisabled();
        ImGui::Checkbox("Mostrar shadow maps (TAB)", &showMaps);
        ImGui::Checkbox("Gizmos das luzes (G)", &showGizmos);
        ImGui::EndDisabled();
        ImGui::TextDisabled("(visualizadores por implementar)");

        ImGui::Checkbox("Tiled light culling", &lighting->tiled);
        ImGui::SameLine();
        ImGui::Checkbox("Heatmap", &lighting->debugTiles);
        ImGui::Checkbox("Refinamento 2.5D", &lighting->use25D);
    }

    ImGui::Separator();
    ImGui::BeginDisabled();
    ImGui::Checkbox("Culling de frustum", &cullingEnabled);
    ImGui::EndDisabled();
    ImGui::Text("draws/frame: %u", engine.getGPU().stats().drawCalls);

    ImGui::Separator();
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
    config.title = "Radion Vegetation";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    Scene scene;
    buildProps(scene, createProps());
    GameObject* sun = buildSun(scene);

    // Shared occupancy grid: 256x256 cells covering the 240x240 ground plane.
    // Grass and trees paint into the same grid so they never overlap.
    VegetationGrid grid;
    grid.create(256, 240.0f);

    GameObject* grassObject = buildGrass(scene, grid);
    GameObject* forestObject = buildForest(scene, grid);

    // Everything about the camera is a fraction of the scene radius, the way
    // the reference sizes it off the loaded model's bounding sphere. Here the
    // ground plane is what sets the scale.
    const f32 sceneRadius = 120.0f;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(sceneRadius * 0.15f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, sceneRadius * 0.08f, sceneRadius * 0.55f));
    cameraObject->lookAt(glm::vec3(0.0f, sceneRadius * 0.04f, 0.0f));
    camera->setPerspective(65.0f, 16.0f / 9.0f, sceneRadius * 0.001f, sceneRadius * 3.5f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    // The reference's own starting angles and ambient. A settings file, when
    // there is one, is applied on top - so a session's tuning survives closing
    // the window, and these stay the starting point rather than the last word.
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 35.0f;
    engine.sky().sunElevation = 45.0f;
    engine.sky().ambient = glm::vec3(0.22f, 0.24f, 0.28f);

    const std::string settingsFile =
        files.prefPath("Radion", "Vegetation") + "vegetation.settings.json";
    EngineSettings::load(engine, settingsFile);

    int debugMode = 0;
    bool showMaps = false;
    bool showGizmos = false;
    bool sunEnabled = true;
    bool cullingEnabled = true;

    // Placeholders: there is no decal art in the asset tree yet, and a
    // procedural mask exercises all three maps with data that agrees with
    // itself - a crater has to have both relief and roughness.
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
    int decalKind = 0;
    f32 decalSize = 2.5f;
    f32 decalThickness = 1.0f;

    MeshPreview treePreview;
    treePreview.create(300, 400);
    int previewSpecies = 0;
    f32 previewYaw = 0.7f;
    GrassInfluence influence;
    f32 treeBrushRadius = 12.0f;
    int treeBrushDensity = 3;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // One sun. The sky owns the direction - it is what the Environment
        // block feeds the shading - and the light follows it, so the cascades
        // and the lighting cannot end up pointing different ways. The Sky
        // panel is what moves it.
        sun->lookAt(-engine.sky().sunDirection);
        sun->getComponent<DirectionalLight>()->setColor(sunEnabled ? glm::vec3(1.0f, 0.96f, 0.88f)
                                                                   : glm::vec3(0.0f));

        // Left click sticks a decal on whatever the cursor is over, by reading
        // the depth the last frame wrote - so it lands on the ground, a column,
        // a sphere, anything that drew. See Scene::pickSurface().
        if (decals && Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const s32 layers[] = {decalBulletHole, decalScorchMark, decalCrack};
            const s32 layer = layers[glm::clamp(decalKind, 0, 2)];
            const glm::vec2 mouse = Input::getMousePosition();

            glm::vec3 hit;
            glm::vec3 hitNormal;
            if (layer >= 0 &&
                Scene::pickSurface(engine.postProcess().sceneDepth(),
                                   engine.postProcess().sceneWidth(),
                                   engine.postProcess().sceneHeight(), mouse.x, mouse.y,
                                   static_cast<u32>(glm::max(1, engine.getWindow().getWidth())),
                                   static_cast<u32>(glm::max(1, engine.getWindow().getHeight())),
                                   glm::inverse(camera->projectionMatrix()),
                                   glm::inverse(camera->viewMatrix()), hit, hitNormal))
            {
                const f32 spin =
                    static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) * glm::two_pi<f32>();
                decals->placeOnSurface(hit, hitNormal, layer, decalSize, decalThickness, spin);
            }
        }

        // Rebuilt every frame rather than accumulated: an influencer is where
        // something IS now, not everywhere it has been.
        Grass* grass = grassObject->getComponent<Grass>();
        if (grass)
        {
            grass->clearInfluencers();
            if (influence.followCamera)
                grass->addInfluencer(cameraObject->globalPosition(), influence.radius,
                                     influence.force);

            // MIDDLE button pushes the grass aside wherever the cursor points,
            // through the same depth pick the decals use. Held, not clicked:
            // an influencer is a thing standing there, so it has to be re-added
            // every frame it is still standing there.
            if (Input::isMouseDown(MIDDLE) && !ImGui::GetIO().WantCaptureMouse)
            {
                const glm::vec2 mouse = Input::getMousePosition();
                glm::vec3 hit;
                glm::vec3 hitNormal;
                if (Scene::pickSurface(
                        engine.postProcess().sceneDepth(), engine.postProcess().sceneWidth(),
                        engine.postProcess().sceneHeight(), mouse.x, mouse.y,
                        static_cast<u32>(glm::max(1, engine.getWindow().getWidth())),
                        static_cast<u32>(glm::max(1, engine.getWindow().getHeight())),
                        glm::inverse(camera->projectionMatrix()),
                        glm::inverse(camera->viewMatrix()), hit, hitNormal))
                    grass->addInfluencer(hit, influence.radius, influence.force);
            }
        }

        scene.update(deltaTime);
        engine.render(scene);

        // After render(): the preview draws with the material's own pipeline,
        // and a Lit one reads frame-wide bindings the forward pass is what
        // leaves bound. See MeshPreview::render().
        Forest* forest = forestObject->getComponent<Forest>();
        if (forest && forest->speciesCount() > 0)
        {
            const u32 species = static_cast<u32>(
                glm::clamp(previewSpecies, 0, static_cast<int>(forest->speciesCount()) - 1));
            const Material materials[2] = {forest->material(species, 0),
                                           forest->material(species, 1)};
            treePreview.render(forest->speciesMesh(species), materials, 2, previewYaw);
        }

        drawCsmPanel(engine, settingsFile, sceneRadius, debugMode, showMaps, showGizmos, sunEnabled,
                     cullingEnabled);
        drawLightsPanel(scene, *cameraObject, sceneRadius);
        drawDecalPanel(decals, decalKind, decalSize, decalThickness);
        drawGrassPanel(grass, &grid, influence);
        drawTreePanel(forest, treePreview, previewSpecies, previewYaw, treeBrushRadius,
                      treeBrushDensity);

        engine.flip();
    }

    for (Material& material : gMaterials)
        MaterialManager::getSingleton().release(material);
    gMaterials.clear();

    // Before shutdown(): these are GPU resources, and the context has to still
    // be alive to release them.
    treePreview.destroy();

    engine.shutdown();
    return 0;
}

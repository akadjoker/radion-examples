#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "FileSystem.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Shadows.h"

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

// No local lights at the start, and every preset below is sized off the scene
// radius - the same shape the reference demo has. Lights are placed where the
// camera is, which beats guessing coordinates on sliders: fly to the spot and
// press the button.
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

GameObject* buildSinbad(Scene& scene)
{
    MeshData meshData;
    if (!Assets().importMesh("sinbad.rmesh", meshData))
        return nullptr;
    MaterialManager::getSingleton().load("sinbad.material", meshData.materials);
    Assets().computeBounds(meshData);
    Assets().computeSubMeshBounds(meshData);
    const MeshHandle mesh = Assets().createMesh(meshData);
    if (!mesh.valid())
        return nullptr;

    Skeleton skeleton;
    if (!RadionSkeletonIO::loadSkeleton("sinbad.rskel", skeleton))
        return nullptr;
    AnimationClip clip;
    if (!RadionSkeletonIO::loadAnimation("sinbad_Dance.ranim", skeleton, clip))
        return nullptr;
    std::vector<AnimationClip> clips;
    clips.push_back(std::move(clip));
    const AnimationSetHandle animationSet = Animations().create(skeleton, clips);
    if (!animationSet.valid())
        return nullptr;

    // Skinned geometry belongs here from the start: a skinned caster takes a
    // different path through the shadow pass than a static one, and finding
    // that out after the fact means redoing the pass.
    GameObject* object = scene.createGameObject("Sinbad");
    object->setPosition(glm::vec3(0.0f, 10.0f, 0.0f));
    object->addComponent<MeshRenderer>(mesh);
    Animator* animator = object->addComponent<Animator>();
    animator->bind(animationSet);
    animator->play("Dance", PlayMode::Loop, 0.0f);
    object->setPosition(glm::vec3(0.0f, 5.0f, -1.0f));
    return object;
}

// Faithful port of the reference demo's CSM panel: same sections, same order,
// same widgets and the same tooltips. The field names differ because this
// engine already had its own (shadowFar is `distance`, extrude is
// `casterExtrusion`, filtroLonge is `farFilterScale`, and so on) - the values
// and their meaning are unchanged.
//
// Two controls stand for things this engine does not have yet and are marked
// as such rather than quietly doing nothing: the shadow-map viewer and the
// light gizmos.
// Lights are created at runtime and the entity SSBO takes them without a
// recompile - which is the whole point of the entity buffer, and what the old
// fixed-size uniform arrays could not do.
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
    config.title = "Radion Playground";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sinbad");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    Scene scene;
    buildProps(scene, createProps());
    GameObject* sun = buildSun(scene);
    if (!buildSinbad(scene))
        return 1;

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
        files.prefPath("Radion", "Playground") + "playground.settings.json";
    EngineSettings::load(engine, settingsFile);

    int debugMode = 0;
    bool showMaps = false;
    bool showGizmos = false;
    bool sunEnabled = true;
    bool cullingEnabled = true;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // One sun. The sky owns the direction - it is what the Environment
        // block feeds the shading - and the light follows it, so the cascades
        // and the lighting cannot end up pointing different ways. The Sky
        // panel is what moves it.
        sun->lookAt(-engine.sky().sunDirection);
        sun->getComponent<DirectionalLight>()->setColor(
            sunEnabled ? glm::vec3(1.0f, 0.96f, 0.88f) : glm::vec3(0.0f));
        scene.update(deltaTime);
        engine.render(scene);

        drawCsmPanel(engine, settingsFile, sceneRadius, debugMode, showMaps, showGizmos,
                     sunEnabled, cullingEnabled);
        drawLightsPanel(scene, *cameraObject, sceneRadius);

        engine.flip();
    }

    for (Material& material : gMaterials)
        MaterialManager::getSingleton().release(material);
    gMaterials.clear();

    engine.shutdown();
    return 0;
}

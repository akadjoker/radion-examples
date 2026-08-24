#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "EnvironmentProbe.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "ReflectionProbe.h"
#include "Scene.h"
#include "Shadows.h"
#include "VolumetricPass.h"

#include <imgui.h>

using namespace Radion;

namespace
{

// What one click found. Kept whole rather than as loose variables so the panel
// reads one thing and cannot show a material from one pick next to a triangle
// from another.
struct Pick
{
    bool hit = false;
    glm::vec3 position = glm::vec3(0.0f);
    f32 distance = 0.0f;
    u32 triangle = 0;
    s32 submesh = -1;
    u32 materialSlot = 0;
    std::string materialName;
    std::string textureFile;
    u32 submeshTriangles = 0;
    AABB submeshBounds;
};

// The triangle the raycast returned indexes the whole index buffer, and a
// SubMesh is a RANGE of that buffer - so which submesh was hit is a matter of
// finding the range the triangle's first index falls in. Exact, unlike testing
// the submesh bounding boxes: in Sponza almost every material spans the whole
// atrium, so their boxes overlap and the nearest box is nearly meaningless.
s32 submeshForTriangle(const MeshData& data, u32 triangle)
{
    const u32 firstIndex = triangle * 3;
    for (usize i = 0; i < data.submeshes.size(); ++i)
    {
        const SubMesh& submesh = data.submeshes[i];
        if (firstIndex >= submesh.indexOffset &&
            firstIndex < submesh.indexOffset + submesh.indexCount)
            return static_cast<s32>(i);
    }
    return -1;
}

// Lights up every surface sharing the picked material. Sponza is one mesh with
// 25 material slots, so this highlights the whole material rather than the one
// triangle - which is what the panel is describing anyway.
class PickHighlight
{
public:
    void apply(MeshHandle mesh, s32 slot, const glm::vec3& color, f32 strength)
    {
        if (slot == mSlot)
            return;
        restore(mesh);
        Mesh* data = Assets().getMesh(mesh);
        if (!data || slot < 0 || static_cast<usize>(slot) >= data->materials.size())
            return;
        Material& material = data->materials[static_cast<usize>(slot)];
        mSaved = material.params.emissive;
        material.params.emissive = glm::vec4(color, strength);
        material.paramsDirty = true;
        mSlot = slot;
    }

    void restore(MeshHandle mesh)
    {
        if (mSlot < 0)
            return;
        if (Mesh* data = Assets().getMesh(mesh))
        {
            if (static_cast<usize>(mSlot) < data->materials.size())
            {
                Material& material = data->materials[static_cast<usize>(mSlot)];
                material.params.emissive = mSaved;
                material.paramsDirty = true;
            }
        }
        mSlot = -1;
    }

private:
    s32 mSlot = -1;
    glm::vec4 mSaved = glm::vec4(0.0f);
};

// Writes the glow into a material for good, as opposed to PickHighlight's
// temporary one. Kept apart from the highlight because they write the same
// field: applying one while the other is up has to put the highlight back
// first, or its saved value would be the highlight colour and restoring it
// would paint the material blue permanently.
void applyPermanentGlow(MeshHandle mesh, u32 slot, const glm::vec3& color, f32 strength,
                        PickHighlight& highlight, EnvironmentProbe& probe)
{
    // The cubemap holds what the world looked like when it was captured, so a
    // light that just came on or went out is not in it until it is captured
    // again. Without this, turning the glow off leaves its colour reflected on
    // every surface in the scene - the reflection outliving its own source.
    probe.invalidate();
    highlight.restore(mesh);
    Mesh* data = Assets().getMesh(mesh);
    if (!data || slot >= data->materials.size())
        return;
    Material& material = data->materials[slot];
    material.params.emissive = glm::vec4(color, strength);
    material.paramsDirty = true;
}

void drawPickPanel(const Pick& pick, const MeshData& data, bool& highlightPick,
                   bool& showPickBounds, MeshHandle mesh, PickHighlight& highlight,
                   EnvironmentProbe& probe, glm::vec3& glowColor, f32& glowStrength)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 330), ImGuiCond_FirstUseEver);
    ImGui::Begin("Pick");

    ImGui::Text("%zu submeshes, %zu materiais", data.submeshes.size(), data.materials.size());
    ImGui::TextDisabled("botao esquerdo para escolher");
    ImGui::Checkbox("Acender o que escolho", &highlightPick);
    ImGui::SameLine();
    ImGui::Checkbox("Caixa", &showPickBounds);
    ImGui::TextDisabled("acende tudo o que partilha o material, nao so o triangulo");
    ImGui::Separator();

    if (!pick.hit)
    {
        ImGui::TextDisabled("Nada escolhido.");
        ImGui::End();
        return;
    }

    ImGui::Text("Submesh %d de %zu", pick.submesh, data.submeshes.size());
    ImGui::Text("Material: %s",
                pick.materialName.empty() ? "(sem nome)" : pick.materialName.c_str());
    ImGui::Text("Slot do material: %u", pick.materialSlot);
    ImGui::Text("Textura: %s", pick.textureFile.empty() ? "(nenhuma)" : pick.textureFile.c_str());

    ImGui::Separator();
    ImGui::Text("Triangulo %u (do buffer inteiro)", pick.triangle);
    ImGui::Text("Triangulos deste submesh: %u", pick.submeshTriangles);
    ImGui::Text("Ponto: %.2f %.2f %.2f", static_cast<double>(pick.position.x),
                static_cast<double>(pick.position.y), static_cast<double>(pick.position.z));
    ImGui::Text("Distancia: %.2f", static_cast<double>(pick.distance));

    if (pick.submesh >= 0)
    {
        const glm::vec3 size = pick.submeshBounds.max - pick.submeshBounds.min;
        ImGui::Text("Caixa do submesh: %.1f x %.1f x %.1f", static_cast<double>(size.x),
                    static_cast<double>(size.y), static_cast<double>(size.z));
    }

    ImGui::Separator();
    ImGui::Text("Acender ESTE material para ficar");
    ImGui::ColorEdit3("Cor##fix", &glowColor.x);
    ImGui::SliderFloat("Forca##fix", &glowStrength, 0.0f, 12.0f, "%.1f");
    if (ImGui::Button("Aplicar glow a este material"))
    {
        applyPermanentGlow(mesh, pick.materialSlot, glowColor, glowStrength, highlight, probe);
        highlightPick = false; // otherwise the blue highlight hides what was just set
    }
    ImGui::SameLine();
    if (ImGui::Button("Apagar"))
        applyPermanentGlow(mesh, pick.materialSlot, glm::vec3(0.0f), 0.0f, highlight, probe);
    ImGui::TextWrapped("Um material sem textura acende limpo - o albedo vem do Kd do .mtl e nao "
                       "ha textura a escurecer a cor. Acende tudo o que usa este material.");

    ImGui::End();
}

void drawGlowPanel(Material& glow, PostProcessStack& post, EnvironmentProbe& probe,
                   bool& glowEnabled, LightingDebugMode& debugMode)
{
    ImGui::SetNextWindowPos(ImVec2(8, 348), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 300), ImGuiCond_FirstUseEver);
    ImGui::Begin("Glow (emissive + bloom)");

    ImGui::Checkbox("Objecto aceso", &glowEnabled);

    bool changed = false;
    changed |= ImGui::ColorEdit3("Cor", &glow.params.emissive.x);
    changed |= ImGui::SliderFloat("Forca", &glow.params.emissive.w, 0.0f, 12.0f, "%.1f");
    if (changed)
        glow.paramsDirty = true;

    ImGui::Separator();
    bool bloomOn = post.isEnabled(PostEffect::Bloom);
    if (ImGui::Checkbox("Bloom (o halo)", &bloomOn))
        post.setEnabled(PostEffect::Bloom, bloomOn);
    if (bloomOn)
    {
        ImGui::SliderFloat("Limite", &post.bloomThreshold, 0.2f, 4.0f, "%.2f");
        ImGui::SliderFloat("Forca do halo", &post.bloomStrength, 0.0f, 1.5f, "%.2f");
    }
    ImGui::TextWrapped("O emissivo da a cor; o halo e o bloom, e o bloom so apanha o que passa "
                       "do limite. Forca abaixo do limite = cor chapada, sem halo. E o emissivo "
                       "nao ilumina o chao - para isso e uma luz a mais.");

    ImGui::Separator();
    ImGui::Text("De onde vem o derrame para os vizinhos");
    ImGui::SliderFloat("Forca do reflexo (probe)", &probe.intensity, 0.0f, 2.0f, "%.2f");
    ImGui::TextWrapped("Duas coisas diferentes fazem o glow parecer afectar o que esta ao lado, e "
                       "nenhuma e iluminacao: o BLOOM espalha-se em espaco de ecra (roda a camara "
                       "e o derrame muda de sitio), e o REFLEXO da probe mostra a superficie "
                       "acesa em tudo o que reflecte (acompanha a curvatura). Poe uma a zero de "
                       "cada vez para ver qual e. Para o glow iluminar o chao a serio era "
                       "preciso uma luz, nao um emissivo.");

    ImGui::Separator();
    ImGui::Text("Debug (para isolar de onde vem uma cor)");
    int mode = static_cast<int>(debugMode);
    bool modeChanged = false;
    modeChanged |= ImGui::RadioButton("Normal", &mode, static_cast<int>(LightingDebugMode::Lit));
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("So o reflexo", &mode,
                                      static_cast<int>(LightingDebugMode::EnvironmentReflection));
    modeChanged |=
        ImGui::RadioButton("Normais", &mode, static_cast<int>(LightingDebugMode::Normals));
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("Albedo", &mode, static_cast<int>(LightingDebugMode::Albedo));
    if (modeChanged)
        debugMode = static_cast<LightingDebugMode>(mode);
    ImGui::TextWrapped("Nas folhas: se a cor estranha desaparece em 'Albedo' mas aparece em "
                       "'So o reflexo', vem da probe - a caixa emissiva vermelha foi capturada "
                       "para o cubemap e as folhas, sem luz directa, so mostram isso.");

    ImGui::End();
}

void drawMirrorPanel(Material& mirror, EnvironmentProbe& probe)
{
    ImGui::SetNextWindowPos(ImVec2(8, 656), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 220), ImGuiCond_FirstUseEver);
    ImGui::Begin("Esfera (reflexo da cena)");

    bool changed = false;
    changed |= ImGui::SliderFloat("Rugosidade", &mirror.params.surface.x, 0.0f, 1.0f, "%.3f");
    changed |= ImGui::SliderFloat("Metalico", &mirror.params.surface.y, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::ColorEdit3("Cor base", &mirror.params.baseColor.x);
    if (changed)
        mirror.paramsDirty = true;

    ImGui::TextWrapped("A rugosidade escolhe o mip do cubemap: 0 e' espelho, 1 quase difuso. O "
                       "metalico decide de onde vem a cor do reflexo - a 1 vem do metal (a cor "
                       "base tinge), a 0 e' so' um brilho por cima do albedo.");

    ImGui::Separator();
    ImGui::SliderFloat("Forca do reflexo", &probe.intensity, 0.0f, 2.0f, "%.2f");
    ImGui::Text("Cubemap %ux%u, %u mips", probe.resolution(), probe.resolution(), probe.mipCount());
    if (ImGui::Button("Recapturar"))
        probe.invalidate();
    ImGui::SameLine();
    ImGui::TextDisabled("apanha o que mudou desde o arranque");
    ImGui::TextWrapped("A propria esfera esta' excluida da captura - se nao estivesse, as seis "
                       "faces so' veriam o interior dela.");

    ImGui::End();
}

// No local lights at the start, and every preset below is sized off the scene
// radius. Lights are placed where the camera is, which beats guessing
// coordinates on sliders: fly to the spot and press the button.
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

// Wireframe stand-ins for every light in gLights, plus the sun if it has one.
// Called BEFORE engine.render() - see the comment further down where the
// pick outline hits the same trap: Engine::update() clears the debug draw
// list at the top of the frame, so anything emitted after render() is gone
// before it is ever drawn.
void drawLightGizmos(GameObject* sunObject, DirectionalLight* sun, f32 sceneRadius)
{
    const auto toColor = [](const glm::vec3& c)
    {
        const auto channel = [](f32 v)
        {
            return static_cast<u8>(glm::clamp(v, 0.0f, 1.0f) * 255.0f);
        };
        return Color(channel(c.r), channel(c.g), channel(c.b));
    };

    if (sun && sun->active())
        DebugDraw().directionalLightGizmo(sunObject->globalPosition(), sunObject->forward(),
                                          toColor(sun->color()), sceneRadius * 0.02f,
                                          sceneRadius * 0.05f);

    for (GameObject* object : gLights)
    {
        const glm::vec3 position = object->globalPosition();
        const glm::vec3 direction = object->forward();
        // Every light class shares ComponentType::Light, so getComponent<T>()
        // hands back whichever light is attached cast to whatever T asks for -
        // it cannot tell a spot from a point. lightType() is the only thing
        // that can, and the cast is only safe after asking it.
        Light* light = object->getComponent<Light>();
        if (!light || !light->active())
            continue;
        const Color color = toColor(light->color());
        switch (light->lightType())
        {
        case LightType::Point:
            DebugDraw().pointLightGizmo(position, static_cast<PointLight*>(light)->range(), color);
            break;
        case LightType::Spot:
        {
            const SpotLight* spot = static_cast<const SpotLight*>(light);
            DebugDraw().spotLightGizmo(position, direction, spot->range(), spot->innerAngle(),
                                       spot->outerAngle(), color);
            break;
        }
        case LightType::Rectangle:
        {
            const RectangleLight* rect = static_cast<const RectangleLight*>(light);
            DebugDraw().rectangleLightGizmo(position, direction, rect->width(), rect->height(),
                                            color);
            break;
        }
        case LightType::Directional:
            break;
        }
    }
}

// Same shape as the reference's DrawLightsPanel: atlas stats and tuning
// first, then the add/remove buttons and the per-light editor. One thing the
// reference has that this does not: a shadow cache (cacheEnabled, the drawn
// vs. cached pass counters) - Radion has no such cache yet (see the TODO on
// Lighting), so there is nothing here to flip a switch on.
void drawLightsPanel(Engine& engine, Lighting& lighting, const std::string& settingsFile,
                     Scene& scene, GameObject& cameraObject, f32 sceneRadius)
{
    ImGui::Begin("Luzes");

    ShadowAtlasSettings& atlas = lighting.atlasSettings();
    ImGui::Text("entidades no SSBO: %u / %zu", lighting.entityCount(), RenderList::MaxLights);
    ImGui::Text("luzes com tile no atlas: %u", lighting.tilesUsed());
    ImGui::Text("luzes sem tile: %u", lighting.lightsWithoutTile());
    ImGui::Text("encolhimento do atlas: %.0f%%",
                static_cast<double>(lighting.atlasScale()) * 100.0);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("100%% = coube tudo a resolucao pedida. Menos que isso\n"
                          "significa que o atlas encheu e TODOS os tiles encolheram.");
    ImGui::Separator();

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
        if (ImGui::Combo("Tile minimo (corte)", &mi, mnomes, 4))
            atlas.minimumTileSize = mins[mi];
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Abaixo deste tamanho a luz nao recebe tile: fica sem\n"
                              "sombra mas CONTINUA a iluminar.");
    }
    ImGui::SliderFloat("Bias slope (spot)", &atlas.biasSlope, 0.0f, 8.0f);
    ImGui::SliderFloat("Bias const (spot)", &atlas.biasConstant, 0.0f, 16.0f);
    ImGui::SliderFloat("Bias point", &atlas.pointBias, 0.0f, 0.05f, "%.4f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Fraccao do ALCANCE da luz, nao unidades de mundo -\n"
                          "a depth_point.frag guarda distancia normalizada.\n\n"
                          "As spot/rect usam glPolygonOffset (as duas de cima);\n"
                          "as point NAO - depth_point.frag escreve gl_FragDepth\n"
                          "a mao, e o polygon offset nao tem efeito sobre isso.");

    ImGui::Separator();
    if (ImGui::Button("Guardar settings"))
        EngineSettings::save(engine, settingsFile);
    ImGui::SameLine();
    if (ImGui::Button("Repor"))
        EngineSettings::load(engine, settingsFile);
    ImGui::TextDisabled("%s", settingsFile.c_str());

    ImGui::Separator();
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

    // The reference demo's per-light editor, section for section. What differs
    // is where the state lives: a light here is a component on a GameObject,
    // so position and direction go through the transform instead of being
    // fields on the light itself.
    ImGui::Separator();
    for (usize i = 0; i < gLights.size(); ++i)
    {
        GameObject* object = gLights[i];
        // Asking for the base class, then branching on lightType() below: the
        // four light classes share one ComponentType, so getComponent<T>()
        // casts blindly to whatever T was named and would report a spot as a
        // point.
        Light* light = object->getComponent<Light>();
        if (!light)
            continue;

        ImGui::PushID(static_cast<int>(i));
        char label[48];
        std::snprintf(label, sizeof(label), "%s %zu", object->name().c_str(), i);
        if (ImGui::CollapsingHeader(label))
        {
            bool active = light->active();
            if (ImGui::Checkbox("Activa", &active))
                light->setActive(active);
            ImGui::SameLine();
            bool shadows = light->castsShadows();
            if (ImGui::Checkbox("Sombra", &shadows))
                light->setCastShadows(shadows);
            ImGui::SameLine();
            bool volumetric = light->volumetric();
            if (ImGui::Checkbox("Volume", &volumetric))
                light->setVolumetric(volumetric);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Feixe visivel no ar so' para ESTA luz.\n"
                                  "Cada uma custa um raymarch -- o normal e' ter 1 ou 2.");

            // What the renderer actually did with this light THIS frame, not
            // what the widgets above just wrote. Matched by position+type
            // instead of index because entities() only holds active lights,
            // so an earlier inactive light in gLights shifts every index
            // after it.
            const RenderLight* entity = nullptr;
            for (const RenderLight& candidate : lighting.entities())
            {
                if (candidate.type == static_cast<RenderLightType>(light->lightType()) &&
                    glm::distance(candidate.position, object->globalPosition()) < 0.01f)
                {
                    entity = &candidate;
                    break;
                }
            }
            const ImVec4 warnColor(1.0f, 0.65f, 0.2f, 1.0f);
            if (!entity)
            {
                ImGui::TextColored(warnColor, "Fora do frame: inactiva ou nao entrou no SSBO.");
            }
            else
            {
                if (light->castsShadows())
                {
                    if (entity->matrixIndex < 0)
                        ImGui::TextColored(
                            warnColor,
                            "Sombra pedida mas SEM tile no atlas -- ilumina, nao ensombra.");
                    else
                        ImGui::TextDisabled("Tile no atlas: indice %d", entity->matrixIndex);
                }
                if (light->volumetric())
                {
                    VolumetricPass* volumetricPass = engine.volumetric();
                    bool masterOn = false;
                    const char* masterName = "";
                    switch (light->lightType())
                    {
                    case LightType::Spot:
                        masterOn = volumetricPass && volumetricPass->spotEnabled;
                        masterName = "spot";
                        break;
                    case LightType::Point:
                        masterOn = volumetricPass && volumetricPass->pointEnabled;
                        masterName = "point";
                        break;
                    case LightType::Rectangle:
                        masterOn = volumetricPass && volumetricPass->rectEnabled;
                        masterName = "rect";
                        break;
                    case LightType::Directional:
                        break;
                    }
                    if (!masterOn)
                        ImGui::TextColored(warnColor,
                                           "Volume pedido mas o mestre das %s esta desligado.",
                                           masterName);
                    else if (light->castsShadows() && entity->matrixIndex < 0)
                        ImGui::TextColored(warnColor,
                                           "Volume ligado mas sem tile: o raymarch nao tem "
                                           "sombra para cortar o feixe.");
                    else
                        ImGui::TextDisabled("Volume activo, mestre ligado.");
                }
            }

            // DragFloat3 and not a slider: the scene is thousands of units
            // across, and a slider spanning the whole radius has no precision
            // left for nudging a light. Drag moves from wherever it is.
            glm::vec3 position = object->position();
            if (ImGui::DragFloat3("Posicao", &position.x, sceneRadius * 0.002f))
                object->setPosition(position);
            if (ImGui::Button("Mover para a camara"))
                object->setPosition(cameraObject.globalPosition());

            glm::vec3 color = light->color();
            if (ImGui::ColorEdit3("Cor", &color.x))
                light->setColor(color);
            f32 intensity = light->intensity();
            if (ImGui::SliderFloat("Intensidade", &intensity, 0.0f, 60.0f))
                light->setIntensity(intensity);

            if (light->lightType() == LightType::Point)
            {
                PointLight* point = static_cast<PointLight*>(light);
                f32 range = point->range();
                if (ImGui::SliderFloat("Range", &range, 1.0f, sceneRadius))
                    point->setRange(range);
            }
            else if (light->lightType() == LightType::Spot)
            {
                SpotLight* spot = static_cast<SpotLight*>(light);
                f32 range = spot->range();
                if (ImGui::SliderFloat("Range", &range, 1.0f, sceneRadius))
                    spot->setRange(range);
                f32 inner = spot->innerAngle();
                f32 outer = spot->outerAngle();
                bool angles = ImGui::SliderFloat("Cone interior", &inner, 1.0f, 60.0f);
                angles |= ImGui::SliderFloat("Cone exterior", &outer, inner + 1.0f, 80.0f);
                if (angles)
                    spot->setAngles(inner, outer);
                // The shadow atlas clamps its FOV to 5 degrees minimum
                // (Lighting.cpp) - below that the shadow/volumetric frustum
                // is wider than the cone drawn here, so it no longer matches
                // what the gizmo shows.
                if (outer < 2.5f)
                    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                                       "Cone tao estreito que a sombra usa FOV minimo (5 graus),\n"
                                       "mais largo que o cone desenhado.");
                // The light has no direction of its own - it points wherever
                // its transform faces - so the slider edits the forward vector
                // and aims the object at a point one unit along the result.
                glm::vec3 direction = object->forward();
                if (ImGui::SliderFloat3("Direccao", &direction.x, -1.0f, 1.0f) &&
                    glm::dot(direction, direction) > 0.0001f)
                    object->lookAt(object->globalPosition() + glm::normalize(direction));
                if (ImGui::Button("Apontar para onde olho"))
                    object->lookAt(object->globalPosition() + cameraObject.forward());
            }
            else if (light->lightType() == LightType::Rectangle)
            {
                RectangleLight* rect = static_cast<RectangleLight*>(light);
                f32 range = rect->range();
                if (ImGui::SliderFloat("Range", &range, 1.0f, sceneRadius))
                    rect->setRange(range);
                f32 width = rect->width();
                f32 height = rect->height();
                bool size = ImGui::SliderFloat("Largura", &width, 1.0f, sceneRadius * 0.3f);
                size |= ImGui::SliderFloat("Altura", &height, 1.0f, sceneRadius * 0.3f);
                if (size)
                    rect->setSize(width, height);
                glm::vec3 normal = object->forward();
                if (ImGui::SliderFloat3("Normal do painel", &normal.x, -1.0f, 1.0f) &&
                    glm::dot(normal, normal) > 0.0001f)
                    object->lookAt(object->globalPosition() + glm::normalize(normal));
                if (ImGui::Button("Apontar para onde olho"))
                    object->lookAt(object->globalPosition() + cameraObject.forward());
            }
        }
        ImGui::PopID();
    }

    ImGui::End();
}

// Same sections, same order, same widgets and the same tooltips as the
// playground demo's CSM panel, minus two things Sponza already has
// elsewhere: the sun (the engine's own "Sky" panel, drawn every frame by
// Engine::flip()) and the "Modo debug" selector (the Glow panel).
void drawCsmPanel(Engine& engine, Scene& scene, const std::string& settingsFile, f32 sceneRadius,
                  bool& cullingEnabled, bool& showLightGizmos, bool& showOcclusionBoxes,
                  bool& vsyncEnabled)
{
    CascadeShadowSettings* settings = engine.cascadeSettings();
    Lighting* lighting = engine.lighting();
    if (!settings || !lighting)
        return;

    ImGui::SetNextWindowPos(ImVec2(400, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340, 470), ImGuiCond_FirstUseEver);
    ImGui::Begin("CSM (sol)");

    ImGui::Text("%d fps  |  raio da cena ~ %.0f un.", engine.getWindow().getFPS(),
                static_cast<double>(sceneRadius));
    ImGui::Separator();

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
        ImGui::Checkbox("Ver cascatas (canto inf. esquerdo)", &engine.debugShowShadowCascades);
        ImGui::Checkbox("Ver atlas (canto inf. direito)", &engine.debugShowShadowAtlas);
        ImGui::Checkbox("Gizmos das luzes (G)", &showLightGizmos);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Wireframe de cada luz: esfera (point), dois cones\n"
                              "apex-a-base (spot, o de fora e o de dentro mais claro\n"
                              "marcam a faixa de falloff), rectangulo com normal (rect)\n"
                              "e um circulo com raios (sol). Tambem por 'G'.");
        ImGui::TextDisabled("modo debug: painel Glow");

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
    if (ImGui::CollapsingHeader("Culling estatico", ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool staticCulling = scene.staticCullingEnabled();
        if (ImGui::Checkbox("BVH activo", &staticCulling))
            scene.setStaticCullingEnabled(staticCulling);
        ImGui::SetItemTooltip("Desligado cai para o loop linear por renderer, como se a arvore nao "
                              "existisse - para comparar.");

        bool occlusion = scene.occlusionQueryEnabled();
        if (ImGui::Checkbox("Oclusao (hardware query)", &occlusion))
            scene.setOcclusionQueryEnabled(occlusion);
        ImGui::SetItemTooltip("Le o resultado de um frame anterior antes de decidir saltar o "
                              "Forward de uma entrada. Precisa do BVH activo. O tempo que aparece "
                              "no scope 'Occlusion poll+filter' e quase todo espera pelo GPU, nao "
                              "trabalho: com a oclusao desligada a mesma espera aparece noutro "
                              "sitio. Compara pelos Draws, nao pelo FPS.");
        ImGui::Text("entradas BVH: %zu", scene.staticIndex().entryCount());
        ImGui::Text("hits no frustum: %zu", scene.lastStaticHitCount());
        ImGui::Text("candidatos testados: %zu", scene.lastOcclusionCandidateCount());

        ImGui::Checkbox("Ver caixas de oclusao", &showOcclusionBoxes);
        ImGui::SetItemTooltip(
            "Verde = visivel no ultimo teste, vermelho = ocluida. Sem cor distinta para uma "
            "entrada nunca testada (pequena/perto demais) - fica sempre visivel por omissao.");

        // With vsync on, the CPU spends most of the frame waiting for the
        // swap - and a blocking GL call (reading a query result) pulls that
        // wait forward into whatever scope happens to make it, which reads
        // as that scope costing many milliseconds it is not actually
        // spending. Turning vsync off is what separates the two.
        if (ImGui::Checkbox("VSync", &vsyncEnabled))
            engine.getWindow().setVSync(vsyncEnabled);
        ImGui::SetItemTooltip(
            "Desliga para medir o custo real: com vsync o CPU espera pelo swap, e uma chamada GL "
            "bloqueante puxa essa espera para dentro do scope que a fizer.");
    }

    ImGui::Separator();
    if (ImGui::Button("Auto (raio da cena)"))
        *settings = CascadeShadowSettings::sizedForScene(sceneRadius);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Poe distancia, extrude e lambda a um ponto de partida calculado do\n"
                          "raio da cena, em vez de um numero fixo que so calha bem numa cena\n"
                          "de outro tamanho. Cascatas e resolucao ficam como estao - subi-las\n"
                          "e um custo real de fps, uma escolha a fazer aqui, nao um default.\n"
                          "A cascata mais longe fica sempre com menos texels/unidade que as\n"
                          "outras - isso e o FOV a abrir com a distancia, nao falta de ajuste.");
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
    config.title = "Radion Sponza";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sponza");
    files.addSearchPath(assetDirectory + "/models/sponza/textures");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();

    // The MeshData is kept for the whole run, not thrown away after upload:
    // the submesh ranges and the material names only exist here. The GPU Mesh
    // keeps neither the names (Material has just a hash) nor a CPU copy of the
    // geometry to raycast against.
    MeshData sponzaData;
    if (!assets.importMesh("sponza.rmesh", sponzaData))
    {
        Log::error("SponzaDemo: could not load sponza.rmesh");
        return 1;
    }
    // MaterialManager::load() replaces the material list POSITIONALLY, by the
    // order materials appear in the file - it does not match them up by name.
    // sponza.mat was exported from the same sponza.obj as sponza.rmesh in the
    // same run, so the order agrees; a material landing on the wrong surface
    // is the first thing to suspect if that ever stops being true.
    MaterialManager::getSingleton().load("sponza.mat", sponzaData.materials);
    // No recalculateTangents() here: the exporter writes a real tangent frame
    // per vertex, built by assimp from the UVs before any vertex welding, and
    // rebuilding it at load would replace it with a worse approximation.
    assets.computeBounds(sponzaData);
    assets.computeSubMeshBounds(sponzaData);

    // The exporter fuses geometry by material, so a handful of submeshes each
    // span the whole atrium - every scene index entry built from them is a
    // box the size of the building, and frustum/occlusion culling has
    // nothing to reject. Splits each oversized one into spatially local
    // pieces over the same shared index buffer before the BVH ever sees it.
    // assets.splitSubMeshes(sponzaData);

    CollisionMesh sponzaCollision;
    assets.buildCollisionMesh(sponzaData, sponzaCollision);

    const MeshHandle sponzaMesh = assets.createMesh(sponzaData);
    if (!sponzaMesh.valid())
        return 1;

    Scene scene;
    GameObject* sponzaObject = scene.createGameObject("Sponza");
    sponzaObject->addComponent<MeshRenderer>(sponzaMesh);
    // Static promises the transform never moves again - true here, nothing
    // ever repositions this object. Without it SceneBVH has nothing to
    // index: entryCount() stays 0 and both the BVH and occlusion query
    // toggles in the CSM panel are inert.
    sponzaObject->setStatic(true);
    scene.rebuildStaticIndex();

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(400.0f);
    controller->setLookButton(RIGHT);
    // Sponza's own units are centimetre-ish and it is a long hall, so the
    // camera starts down one end looking along it.
    cameraObject->setPosition(glm::vec3(1100.0f, 250.0f, 0.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 250.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 1.0f, 6000.0f);
    scene.setActiveCamera(camera);

    // Sponza's own units are centimetre-ish; the hall runs about 2600 long,
    // 1000 across. Everything the light panel sizes off this is a fraction of
    // it, the same way the playground demo sizes off its ground plane.
    const f32 sceneRadius = 1300.0f;

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    // The glowing object: a box standing in the middle of the hall, so the
    // glow has somewhere obvious to be and the pick has something other than
    // Sponza to land on.
    const MeshHandle glowMesh = assets.createBox(glm::vec3(60.0f, 60.0f, 60.0f));
    if (!glowMesh.valid())
        return 1;
    GameObject* glowObject = scene.createGameObject("Glow box");
    MeshRenderer* glowRenderer = glowObject->addComponent<MeshRenderer>(glowMesh);
    Material glowMaterial;
    glowMaterial.flags |= MaterialLit;
    glowMaterial.params.baseColor = glm::vec4(0.02f, 0.02f, 0.02f, 1.0f);
    // Off to one side and not blinding: at the centre of the atrium with
    // strength 5 it was the brightest thing in the probe's cubemap, and every
    // surface in Sponza came back tinted red by its own reflection.
    glowMaterial.params.emissive = glm::vec4(1.0f, 0.35f, 0.12f, 2.0f);
    glowMaterial.params.surface.x = 0.3f;
    glowMaterial.paramsDirty = true;
    glowRenderer->setMaterialOverride(0, glowMaterial);
    glowObject->setPosition(glm::vec3(-500.0f, 90.0f, 350.0f));
    Material& glow = *const_cast<Material*>(glowRenderer->materialOverrides());

    engine.postProcess().setEnabled(PostEffect::Bloom, true);

    // The engine leaves every volumetric master switch off so a demo pays the
    // raymarch only if it wants the look. This one does: the spot and rect
    // lights the panel creates already ask for a beam per light, and without
    // the master switch that request went nowhere.
    if (VolumetricPass* volumetric = engine.volumetric())
    {
        volumetric->spotEnabled = true;
        volumetric->rectEnabled = true;
    }

    // The mirror ball, standing where the probe is. Everything that makes it
    // work is already in the lit shader: metallic drives F0, roughness picks
    // the mip, and the probe's box gives the parallax correction that puts
    // the arches where they really are instead of infinitely far away.
    const MeshHandle mirrorMesh = assets.createSphere(140.0f, 48, 64);
    if (!mirrorMesh.valid())
        return 1;
    GameObject* mirrorObject = scene.createGameObject("Mirror ball");
    MeshRenderer* mirrorRenderer = mirrorObject->addComponent<MeshRenderer>(mirrorMesh);
    Material mirrorMaterial;
    // MaterialReflection is what lets the probe reach this surface at all -
    // without it the shader is compiled without the environment term, which
    // is how every other material in the scene stays out of it.
    mirrorMaterial.flags |= MaterialLit | MaterialReceiveShadow | MaterialReflection;
    mirrorMaterial.params.baseColor = glm::vec4(0.95f, 0.96f, 0.97f, 1.0f);
    // Roughness low but not zero: a perfect mirror reads every artefact of a
    // finite cubemap, and a trace of blur is what a real polished surface has
    // anyway.
    mirrorMaterial.params.surface.x = 0.06f;
    mirrorMaterial.params.surface.y = 1.0f;
    mirrorMaterial.paramsDirty = true;
    mirrorRenderer->setMaterialOverride(0, mirrorMaterial);
    mirrorObject->setPosition(glm::vec3(0.0f, 300.0f, 0.0f));
    Material& mirror = *const_cast<Material*>(mirrorRenderer->materialOverrides());

    // A probe in the middle of the hall: Sponza is the case local probes exist
    // for - the reflection should show the arches, not the sky.
    EnvironmentProbe& probe = engine.environmentProbe();
    probe.position = glm::vec3(0.0f, 300.0f, 0.0f);
    probe.extents = glm::vec3(1300.0f, 500.0f, 600.0f);
    probe.content = EnvironmentProbe::Content::SkyAndWorld;
    probe.refresh = EnvironmentProbe::Refresh::Automatic;
    probe.nearPlane = 5.0f;
    probe.farPlane = 6000.0f;
    // The ball stands at the capture point, so without this the six faces
    // would see nothing but the inside of it.
    probe.excludeMesh = mirrorMesh;
    // 128 is the engine's default and it shows on a near-mirror, where the
    // shader reads mip 0 straight: the atrium comes back visibly soft. Six
    // faces at 512 is a fair price for the one surface the demo is about.
    probe.create(512);

    // A second, local probe further down the hall from the mirror ball -
    // testing that ReflectionProbe (scene/) picks the nearest probe per
    // object instead of every reflective surface in the scene sharing
    // Engine's one global probe above. Its own extents box is small and far
    // from the ball's, so the two never compete for the same object - see
    // resolveNearestProbe()'s gating comment in Scene.cpp.
    const MeshHandle probeCubeMesh = assets.createBox(glm::vec3(80.0f));
    GameObject* probeCubeObject = scene.createGameObject("Reflection probe cube");
    MeshRenderer* probeCubeRenderer = probeCubeObject->addComponent<MeshRenderer>(probeCubeMesh);
    Material probeCubeMaterial;
    probeCubeMaterial.flags |= MaterialLit | MaterialReceiveShadow | MaterialReflection;
    probeCubeMaterial.params.baseColor = glm::vec4(0.95f, 0.96f, 0.97f, 1.0f);
    probeCubeMaterial.params.surface.x = 0.08f;
    probeCubeMaterial.params.surface.y = 1.0f;
    probeCubeMaterial.paramsDirty = true;
    probeCubeRenderer->setMaterialOverride(0, probeCubeMaterial);
    // Further down the same corridor the camera already starts facing
    // (1100,250,0) -> (0,250,0) - past the ball, not off to the side: the
    // hall is much narrower in Z than in X, and -900 in Z landed outside the
    // building entirely.
    const glm::vec3 probeCubePosition(-600.0f, 60.0f, 0.0f);
    probeCubeObject->setPosition(probeCubePosition);

    GameObject* probeObject = scene.createGameObject("Reflection probe");
    ReflectionProbe* localProbe = probeObject->addComponent<ReflectionProbe>();
    localProbe->create(256);
    localProbe->probe().position = probeCubePosition;
    localProbe->probe().extents = glm::vec3(300.0f, 300.0f, 300.0f);
    localProbe->probe().content = EnvironmentProbe::Content::SkyAndWorld;
    localProbe->probe().refresh = EnvironmentProbe::Refresh::Automatic;
    localProbe->probe().nearPlane = 5.0f;
    localProbe->probe().farPlane = 6000.0f;
    localProbe->probe().excludeMesh = probeCubeMesh;

    const std::string settingsFile = files.prefPath("Radion", "Sponza") + "sponza.settings.json";
    if (CascadeShadowSettings* settings = engine.cascadeSettings())
        *settings = CascadeShadowSettings::sizedForScene(sceneRadius);
    EngineSettings::load(engine, settingsFile);

    scene.update(0.0f);

    Pick pick;
    PickHighlight highlight;
    bool highlightPick = true;
    bool showPickBounds = false;
    glm::vec3 fixedGlowColor(1.0f, 0.45f, 0.12f);
    f32 fixedGlowStrength = 5.0f;
    LightingDebugMode debugMode = LightingDebugMode::Lit;
    bool glowEnabled = true;
    glm::vec4 glowColorWhenOn = glow.params.emissive;

    bool cullingEnabled = true;
    bool showLightGizmos = false;
    bool showOcclusionBoxes = false;
    bool vsyncEnabled = true; // Window::create() sets swap interval 1

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        sunObject->lookAt(-engine.sky().sunDirection);

        if (Input::isKeyPressed(KEY_G) && !ImGui::GetIO().WantCaptureKeyboard)
            showLightGizmos = !showLightGizmos;

        if (glowEnabled && glow.params.emissive.w <= 0.0f)
            glow.params.emissive = glowColorWhenOn;
        const glm::vec4 wanted = glowEnabled ? glow.params.emissive : glm::vec4(0.0f);
        if (glow.params.emissive != wanted)
        {
            if (glowEnabled)
                glowColorWhenOn = glow.params.emissive;
            glow.params.emissive = wanted;
            glow.paramsDirty = true;
            probe.invalidate(); // see applyPermanentGlow: the cubemap is stale now
        }
        else if (glowEnabled)
        {
            glowColorWhenOn = glow.params.emissive;
        }

        if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            Platform::Window& window = engine.getWindow();
            int drawableWidth = 0;
            int drawableHeight = 0;
            window.getDrawableSize(drawableWidth, drawableHeight);
            const PresentationView presentation = computePresentation(
                engine.presentation(), static_cast<u32>(glm::max(1, drawableWidth)),
                static_cast<u32>(glm::max(1, drawableHeight)));
            camera->setAspect(presentation.aspect);

            const glm::vec2 mouse = Input::getMousePosition();
            const f32 mouseX = mouse.x * drawableWidth / glm::max(1, window.getWidth());
            const f32 mouseY = mouse.y * drawableHeight / glm::max(1, window.getHeight());
            const Rect& rect = presentation.rect;
            const FloatRect viewport(static_cast<f32>(rect.x), static_cast<f32>(rect.y),
                                     static_cast<f32>(rect.width), static_cast<f32>(rect.height));
            const Ray worldRay = camera->rayFromMouse(mouseX, mouseY, viewport);

            // Into Sponza's own space: the collision mesh and the submesh
            // bounds are both in mesh space, so the ray has to go there rather
            // than the geometry coming out.
            const glm::mat4 toLocal = glm::inverse(sponzaObject->globalTransform());
            Ray localRay;
            localRay.origin = glm::vec3(toLocal * glm::vec4(worldRay.origin, 1.0f));
            localRay.direction =
                glm::normalize(glm::vec3(toLocal * glm::vec4(worldRay.direction, 0.0f)));

            Pick found;
            f32 t = 0.0f;
            u32 triangle = 0;
            if (assets.raycast(sponzaCollision, localRay, t, triangle))
            {
                found.hit = true;
                found.distance = t;
                found.triangle = triangle;
                found.position =
                    glm::vec3(sponzaObject->globalTransform() *
                              glm::vec4(localRay.origin + localRay.direction * t, 1.0f));
                found.submesh = submeshForTriangle(sponzaData, triangle);
                if (found.submesh >= 0)
                {
                    const SubMesh& submesh =
                        sponzaData.submeshes[static_cast<usize>(found.submesh)];
                    found.materialSlot = submesh.materialSlot;
                    found.submeshTriangles = submesh.indexCount / 3;
                    found.submeshBounds = submesh.bounds;
                    if (submesh.materialSlot < sponzaData.materials.size())
                        found.materialName = sponzaData.materials[submesh.materialSlot].name;
                    // MeshData::materialTextureFiles is an ObjImporter-only field; with the
                    // native format the textures live in the loaded Material itself, so the
                    // name comes back from the asset manager's texture registry instead.
                    if (const Mesh* mesh = assets.getMesh(sponzaMesh))
                    {
                        if (submesh.materialSlot < mesh->materials.size())
                        {
                            const TextureHandle albedo =
                                mesh->materials[submesh.materialSlot].textures[SlotAlbedo].texture;
                            if (albedo.valid())
                                found.textureFile = assets.textureName(albedo);
                        }
                    }
                }
            }
            pick = found;
            if (highlightPick)
            {
                if (found.hit)
                    highlight.apply(sponzaMesh, static_cast<s32>(found.materialSlot),
                                    glm::vec3(0.1f, 0.6f, 1.0f), 2.5f);
                else
                    highlight.restore(sponzaMesh);
            }
        }

        // BEFORE the render, not after: Engine::update() clears the debug
        // draw list at the top of every frame, so a command issued after
        // engine.render() is wiped by the next update() without ever being
        // drawn. That is why this outline was invisible - the call was fine,
        // the moment was not.
        // The picked submesh, outlined. DebugDraw's outline used to be
        // whole-mesh only, which is useless here: Sponza is ONE mesh of 393
        // submeshes, so it would draw a border around the entire building.
        // outlineRange() takes the submesh's slice of the index buffer, so the
        // border follows the actual silhouette of what was clicked.
        //
        // The bounding box stays as well, and the two say different things: the
        // outline is the shape, the box is the extent the renderer culls with -
        // seeing a small arch inside a box that spans the atrium is what makes
        // it obvious why picking by box would have been useless.
        if (pick.hit && pick.submesh >= 0)
        {
            const SubMesh& submesh = sponzaData.submeshes[static_cast<usize>(pick.submesh)];
            DebugDraw().outlineRange(sponzaMesh, sponzaObject->globalTransform(),
                                     submesh.indexOffset, submesh.indexCount, Color::Orange, 3.0f);
            if (showPickBounds)
            {
                DebugDraw().box(transformAABB(pick.submeshBounds, sponzaObject->globalTransform()),
                                Color::Yellow);
            }
        }

        if (showLightGizmos)
            drawLightGizmos(sunObject, sun, sceneRadius);
        if (showOcclusionBoxes)
            scene.debugDrawOcclusion();

        scene.update(deltaTime);
        engine.render(scene);

        drawPickPanel(pick, sponzaData, highlightPick, showPickBounds, sponzaMesh, highlight, probe,
                      fixedGlowColor, fixedGlowStrength);
        drawGlowPanel(glow, engine.postProcess(), probe, glowEnabled, debugMode);
        engine.lighting()->debugMode = debugMode;
        drawMirrorPanel(mirror, probe);
        drawCsmPanel(engine, scene, settingsFile, sceneRadius, cullingEnabled, showLightGizmos,
                     showOcclusionBoxes, vsyncEnabled);
        if (Lighting* lighting = engine.lighting())
            drawLightsPanel(engine, *lighting, settingsFile, scene, *cameraObject, sceneRadius);

        engine.flip();
    }

    // Sponza's materials live in the shared mesh, so a highlight left behind
    // would outlast this demo.
    highlight.restore(sponzaMesh);

    engine.shutdown();
    return 0;
}

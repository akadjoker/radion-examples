
#pragma once

#include "AssetManager.h"
#include "Color.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "EnvironmentProbe.h"
#include "Forest.h"
#include "GrassRender.h"
#include "Light.h"
#include "Lighting.h"
#include "Material.h"
#include "MeshPreview.h"
#include "PostProcess.h"
#include "ProcTree.h"
#include "RenderList.h"
#include "Scene.h"
#include "Shadows.h"
#include "VegetationGrid.h"
#include "VolumetricPass.h"

#include <cstdio>
#include <glm/glm.hpp>
#include <imgui.h>
#include <string>
#include <vector>

namespace Radion
{
namespace demo
{

// ---------------------------------------------------------------- variaveis

// As luzes locais criadas pelo painel "Luzes". Vivem aqui porque os botoes
// "+/-" do painel e o gizmo de debug partilham a mesma lista.
inline std::vector<GameObject*> gLights;

// ------------------------------------------------------- criar luzes locais

// Mesmo comportamento do Sponza: sem luzes locais no inicio, os presets sao
// dimensionados a partir do raio da cena, e as luzes sao colocadas onde a
// camera esta - voa para o sitio e carrega no botao.
inline void addPointLight(Scene& scene, const glm::vec3& position, f32 sceneRadius)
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

inline void addSpotLight(Scene& scene, const glm::vec3& position, const glm::vec3& direction,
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
    // lookAt toma um PONTO em espaco de mundo, nao uma direccao: passar o
    // vector unitario directo apontava todas as luzes para a origem do mundo
    // em vez de para onde a camera olhava.
    object->lookAt(position + direction);
    gLights.push_back(object);
}

inline void addRectLight(Scene& scene, const glm::vec3& position, const glm::vec3& direction,
                         f32 sceneRadius)
{
    GameObject* object = scene.createGameObject("Rect light");
    RectangleLight* light = object->addComponent<RectangleLight>();
    light->setColor(glm::vec3(1.0f, 0.97f, 0.92f));
    // As area lights precisam de mais: a energia espalha-se pelo angulo solido.
    light->setIntensity(40.0f);
    light->setRange(sceneRadius * 0.45f);
    light->setSize(sceneRadius * 0.05f, sceneRadius * 0.08f);
    light->setCastShadows(true);
    light->setVolumetric(true);
    object->setPosition(position);
    object->lookAt(position + direction);
    gLights.push_back(object);
}

// --------------------------------------------------------------- gizmos

inline Color toColor(const glm::vec3& c)
{
    const auto channel = [](f32 v)
    {
        return static_cast<u8>(glm::clamp(v, 0.0f, 1.0f) * 255.0f);
    };
    return Color(channel(c.r), channel(c.g), channel(c.b));
}

// Wireframe para cada luz em gLights, mais o sol se existir. Chamar ANTES de
// engine.render() - o Engine::update() limpa a lista de debug draw no topo do
// frame, por isso tudo o que for emitido depois do render() desaparece antes
// de ser desenhado.
inline void drawLightGizmos(GameObject* sunObject, DirectionalLight* sun, f32 sceneRadius)
{
    if (sun && sun->active())
        DebugDraw().directionalLightGizmo(sunObject->globalPosition(), sunObject->forward(),
                                          toColor(sun->color()), sceneRadius * 0.02f,
                                          sceneRadius * 0.05f);

    for (GameObject* object : gLights)
    {
        const glm::vec3 position = object->globalPosition();
        const glm::vec3 direction = object->forward();
        // Todas as classes de luz partilham ComponentType::Light, por isso
        // getComponent<T>() devolve a luz que estiver anexada com o cast para
        // o T pedido - nao distingue spot de point. lightType() e a unica
        // forma de saber, e o cast so e seguro depois de perguntar.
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

// --------------------------------------------------------------- painel luzes

// Versao completa do Sponza: stats do atlas primeiro, depois os botoes
// add/remove e o editor por luz. A lista de luzes vive em `gLights`.
inline void drawLightsPanel(Engine& engine, Lighting& lighting, const std::string& settingsFile,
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

    // Editor por luz, secao a secao. O estado vive onde esta: a luz e um
    // componente de um GameObject, por isso posicao/direccao passam pelo
    // transform em vez de serem campos da propria luz.
    ImGui::Separator();
    for (usize i = 0; i < gLights.size(); ++i)
    {
        GameObject* object = gLights[i];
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

            // O que o renderer fez com esta luz ESTE frame, nao o que os
            // widgets acima acabaram de escrever. Casado por posicao+tipo em
            // vez de indice porque entities() so guarda luzes activas.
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

            // DragFloat3 e nao slider: a cena tem milhares de unidades e um
            // slider a abranger o raio todo nao tem precisao para nudge.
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
                if (outer < 2.5f)
                    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                                       "Cone tao estreito que a sombra usa FOV minimo (5 graus),\n"
                                       "mais largo que o cone desenhado.");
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

// ------------------------------------------------------------------ painel CSM

// Mesmas seccoes, mesma ordem, mesmos widgets e tooltips do painel do Sponza.
// A seccao "Sol" nao esta aqui porque o engine ja desenha o painel "Sky"
// todos os frames em Engine::flip() - este painel afina as cascatas e o bias.
inline void drawCsmPanel(Engine& engine, const std::string& settingsFile, f32 sceneRadius,
                         bool& cullingEnabled, bool& showLightGizmos, DirectionalLight* sun)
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

    // O interruptor das cascatas nao esta nos settings: a ShadowPass procura
    // uma luz direccional com RenderLightCastShadow e, se nao houver nenhuma,
    // deixa o frame sem shadow map - por isso e' a propria luz que liga e
    // desliga o passo inteiro, e nao um flag a mais no CascadeShadowSettings.
    const bool sunShadows = sun && sun->castsShadows();
    if (sun)
    {
        bool enabled = sunShadows;
        if (ImGui::Checkbox("Sombras do sol (cascatas)", &enabled))
            sun->setCastShadows(enabled);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Desligado, o passo das cascatas nem chega a correr:\n"
                              "a cena fica so' com a luz directa e o ambiente.");
        ImGui::Separator();
    }

    ImGui::BeginDisabled(sun && !sunShadows);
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

        // Qualidade por cascata em TEXELS POR UNIDADE DE MUNDO: resolucao a
        // dividir pela area que a cascata cobre. E' isto que decide o
        // serrilhado, nao a resolucao sozinha.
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
    ImGui::EndDisabled();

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

// ------------------------------------------------------------------ glow / post-process

// Painel completo do Sponza: o objecto emissivo (cor/forca), o bloom (limite/
// forca do halo), o reflexo da probe e o modo de debug da iluminacao. Usa um
// `Material` que o demo ja tenha aceso (ex.: a caixa de glow) - o painel so
// mexe nos params; ligar/desligar o objecto fica no `glowEnabled`.
inline void drawGlowPanel(Material& glow, PostProcessStack& post, EnvironmentProbe& probe,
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

// ------------------------------------------------------------------ erva (grass)

// Estado dos influenciadores da erva (o demo e' quem decide como os usa).
struct GrassInfluence
{
    bool followCamera = true;
    f32 radius = 6.0f;
    f32 force = 1.0f;
};

// Painel da erva do demo vegetation, secao a secao. O campo "Simular" nao
// tem equivalente aqui (o passo de Verlet nao e desligavel) - mostra-se
// desactivado em vez de nao fazer nada em silencio.
inline void drawGrassPanel(Grass* grass, const VegetationGrid* grid, GrassInfluence& influence)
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

// ------------------------------------------------------------------ arvores (ProcTree)

// Painel das arvores do demo vegetation, com PREVIEW: a especie em edicao e'
// renderizada num target offscreen (MeshPreview) e mostrada no painel via
// ImGui::Image - mudar um dos vinte parametros ve-se logo sem ter de voar
// ate uma arvore na cena. O demo e' quem cria/liberta o preview e o renderiza
// todos os frames antes de chamar este painel.
inline void drawTreePanel(Forest* forest, MeshPreview& preview, int& species, f32& previewYaw,
                          f32& brushRadius, int& brushDensity)
{
    if (!forest)
        return;

    ImGui::SetNextWindowPos(ImVec2(8, 620), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(400, 700), ImGuiCond_FirstUseEver);
    ImGui::Begin("Arvores (ProcTree)");

    ImGui::Text("%u arvores, %u visiveis, %u especies", forest->count(), forest->visibleCount(),
                forest->speciesCount());

    // O custo que decide se isto corre ou nao, e nao e obvio a olho - a
    // referencia mostra-o ao vivo pela mesma razao.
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

    // Uma especie sozinha num target offscreen. Sem isto, mudar um dos vinte
    // parametros significava voar ate uma arvore real na cena para ver o que
    // ela fazia.
    const u32 texture = preview.textureId();
    if (texture != 0)
    {
        // V invertido: o target e bottom-up, o ImGui nao.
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
    // Regenera no RELEASE, nao em cada pixel arrastado: uma arvore sao
    // milhares de vertices e um rebuild completo da malha.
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

} // namespace demo
} // namespace Radion

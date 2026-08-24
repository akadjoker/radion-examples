// WaterDemo - proves the render-to-texture path end to end: a reflection
// sub-pass into its own smaller target, a scene-colour copy for refraction,
// and a water plane sampling both. Everything upstream of this (RenderList,
// ForwardPass, the named-target registry, the clip plane living on the
// camera) is engine code in render/; this file only assembles one scene and
// drives the frame sequence a technique-based renderer does not yet do for
// itself, because there is no Scene layer to own that sequencing.
#include "AssetManager.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Log.h"
#include "MaterialManager.h"
#include "OffscreenTarget.h"
#include "RenderList.h"
#include "Renderer.h"
#include "WaterPass.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <cmath>
#include <vector>

using namespace Radion;

namespace
{

constexpr f32 kWaterLevel = 0.0f;

struct DemoObject
{
    MeshHandle mesh;
    Material material;
    glm::mat4 model = glm::mat4(1.0f);
};

// reflects, per-object: MaterialReflection is what reflectionList's filter
// checks (see main()) - an object without it is real geometry only, never
// mirrored, the same way MaterialCastShadow would gate a shadow view. Nothing
// here ever sets MaterialRefraction; that stays reserved for water/glass-like
// materials the way waterMaterial uses it below, not for what a surface shows
// reflected.
Material makeUnlit(const glm::vec3& color, bool reflects)
{
    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    if (reflects)
        material.flags |= MaterialReflection;
    // Reflecting the view (see reflectionMatrix) mirrors winding along with
    // everything else; a pipeline baked with back-face culling would cull the
    // wrong side during the reflection sub-pass. No per-draw raster override
    // exists yet to flip it back, so objects in this scene simply do not cull.
    material.cull = CullMode::None;
    return material;
}

// point' = reflect point across the world-space plane y = level.
glm::mat4 reflectionMatrix(f32 level)
{
    glm::mat4 m(1.0f);
    m[1][1] = -1.0f;
    return glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f * level, 0.0f)) * m;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion WaterDemo";
    if (!engine.initialize(config))
        return 1;

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "assets"
#endif
    FileSystem::getSingleton().addSearchPath(RADION_ASSET_DIR);

    GPU& gpu = engine.getGPU();
    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();

    int windowWidth = 0, windowHeight = 0;
    engine.getWindow().getDrawableSize(windowWidth, windowHeight);
    const u32 width = static_cast<u32>(windowWidth);
    const u32 height = static_cast<u32>(windowHeight);

    // ---- scene: a few shapes above a flat water plane ----
    std::vector<DemoObject> objects;
    auto spawn = [&](MeshHandle mesh, const glm::vec3& color, const glm::vec3& position,
                     bool reflects)
    {
        DemoObject object;
        object.mesh = mesh;
        object.material = makeUnlit(color, reflects);
        object.model = glm::translate(glm::mat4(1.0f), position);
        objects.push_back(object);
    };

    // Box and sphere show up in the reflection; the cone deliberately does
    // not (MaterialReflection left unset) - proof the per-object filter on
    // reflectionList actually gates something, not that everything mirrors.
    spawn(assets.createBox(glm::vec3(2.0f)), glm::vec3(0.9f, 0.3f, 0.2f),
         glm::vec3(-4.0f, 1.5f, 0.0f), true);
    spawn(assets.createSphere(1.2f), glm::vec3(0.2f, 0.6f, 0.9f), glm::vec3(0.0f, 1.8f, -2.0f),
         true);
    spawn(assets.createCone(1.0f, 2.0f), glm::vec3(0.6f, 0.3f, 0.9f), glm::vec3(4.0f, 1.3f, 1.0f),
         false);

    for (DemoObject& object : objects)
    {
        if (!object.mesh.valid())
        {
            Log::error("WaterDemo: a primitive failed to upload");
            return 1;
        }
        Mesh* mesh = assets.getMesh(object.mesh);
        materials.resolvePipeline(object.material, mesh->colorLayout);
        materials.sync(object.material);
    }

    const MeshHandle waterMesh = assets.createPlane(30.0f, 30.0f, 1, 1, 1.0f);
    Material waterMaterial;
    waterMaterial.flags |= MaterialRefraction; // categoryOf() -> RenderCategory::Refraction
    waterMaterial.params.baseColor = glm::vec4(0.6f, 0.75f, 0.8f, 1.0f);
    waterMaterial.params.custom0.x = 0.02f; // Fresnel F0
    if (!waterMesh.valid())
    {
        Log::error("WaterDemo: water plane failed to upload");
        return 1;
    }
    materials.resolvePipeline(waterMaterial, assets.getMesh(waterMesh)->colorLayout);
    materials.sync(waterMaterial);
    const glm::mat4 waterModel =
        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kWaterLevel, 0.0f));

    // ---- render targets: reflection (half res, it is never seen sharp up
    // close), the main scene colour, and its copy for refraction ----
    OffscreenTarget reflectionRT;
    OffscreenTarget sceneRT;
    OffscreenTarget refractionRT;
    if (!reflectionRT.create(width / 2, height / 2, Format::RGBA8, Format::Depth24,
                             "water.reflection") ||
        !sceneRT.create(width, height, Format::RGBA8, Format::Depth24, "water.scene") ||
        !refractionRT.create(width, height, Format::RGBA8, Format::Depth24, "water.refraction"))
    {
        Log::error("WaterDemo: failed to create a render target");
        return 1;
    }

    RenderList mainList;
    RenderList reflectionList;
    RenderList waterList;

    // Only objects that opted in (MaterialReflection) get collected here -
    // see makeUnlit(). Without this every object would appear mirrored
    // whether it made sense or not.
    reflectionList.setFilter(MaterialReflection);

    Renderer renderer;
    if (!renderer.addDefaultPasses())
        return 1;

    WaterPass waterPass;
    if (!waterPass.setup())
    {
        Log::error("WaterDemo: WaterPass failed to set up");
        return 1;
    }

    f32 orbit = 0.0f;
    f32 elapsed = 0.0f;
    f32 distance = 14.0f;
    bool showReflection = true;

    while (engine.update())
    {
        Platform::Window& window = engine.getWindow();
        int w = 0, h = 0;
        window.getDrawableSize(w, h);
        const f32 aspect = h > 0 ? static_cast<f32>(w) / static_cast<f32>(h) : 1.0f;

        const f32 dt = 1.0f / 60.0f;
        elapsed += dt;
        orbit += dt * 0.2f;

        const glm::vec3 eye(std::cos(orbit) * distance, 4.5f, std::sin(orbit) * distance);
        const glm::vec3 lookAt(0.0f, 1.0f, 0.0f);
        const glm::mat4 projection = glm::perspective(glm::radians(55.0f), aspect, 0.1f, 200.0f);
        const glm::mat4 view = glm::lookAt(eye, lookAt, glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::mat4 viewProj = projection * view;

        // ---- 1. reflection sub-pass: mirrored view, clipped to y >= water,
        // rendered into its own smaller target ----
        const glm::mat4 reflectWorld = reflectionMatrix(kWaterLevel);
        const glm::mat4 reflectView = view * reflectWorld;
        const glm::mat4 reflectViewProj = projection * reflectView;
        const glm::vec3 reflectEye = glm::vec3(reflectWorld * glm::vec4(eye, 1.0f));

        reflectionList.setCamera(reflectViewProj, reflectEye);
        reflectionList.clear();
        for (const DemoObject& object : objects)
        {
            if (const Mesh* mesh = assets.getMesh(object.mesh))
                reflectionList.submit(object.mesh, *mesh, object.model, &object.material, 1);
        }
        reflectionList.sort();

        ClearValue reflectClear;
        reflectClear.bits = ClearColor | ClearDepth;
        reflectClear.color[0] = 0.4f;
        reflectClear.color[1] = 0.55f;
        reflectClear.color[2] = 0.7f; // sky colour: what the water sees where nothing is drawn
        gpu.setTarget(reflectionRT.target, reflectClear);

        FrameContext reflectFrame;
        reflectFrame.list = &reflectionList;
        reflectFrame.view = reflectView;
        reflectFrame.projection = projection;
        reflectFrame.viewProjection = reflectViewProj;
        reflectFrame.cameraPosition = reflectEye;
        reflectFrame.clipPlane = glm::vec4(0.0f, 1.0f, 0.0f, -kWaterLevel);
        reflectFrame.target = reflectionRT.target;
        reflectFrame.viewport.width = static_cast<f32>(reflectionRT.width);
        reflectFrame.viewport.height = static_cast<f32>(reflectionRT.height);
        reflectFrame.width = reflectionRT.width;
        reflectFrame.height = reflectionRT.height;
        reflectFrame.time = elapsed;
        reflectFrame.deltaTime = dt;
        renderer.execute(reflectFrame);
        assets.publishRenderTarget(kReflectionTargetName, reflectionRT.color);

        // ---- 2. main opaque pass, into its own colour+depth target (not the
        // screen directly - water still needs to draw into this same depth
        // buffer afterwards) ----
        mainList.setCamera(viewProj, eye);
        mainList.clear();
        for (const DemoObject& object : objects)
        {
            if (const Mesh* mesh = assets.getMesh(object.mesh))
                mainList.submit(object.mesh, *mesh, object.model, &object.material, 1);
        }
        mainList.sort();

        ClearValue sceneClear;
        sceneClear.bits = ClearColor | ClearDepth;
        sceneClear.color[0] = 0.05f;
        sceneClear.color[1] = 0.06f;
        sceneClear.color[2] = 0.08f;
        gpu.setTarget(sceneRT.target, sceneClear);

        FrameContext mainFrame;
        mainFrame.list = &mainList;
        mainFrame.view = view;
        mainFrame.projection = projection;
        mainFrame.viewProjection = viewProj;
        mainFrame.cameraPosition = eye;
        mainFrame.target = sceneRT.target;
        mainFrame.sceneColor = sceneRT.color;
        mainFrame.sceneDepth = sceneRT.depth;
        mainFrame.viewport.width = static_cast<f32>(sceneRT.width);
        mainFrame.viewport.height = static_cast<f32>(sceneRT.height);
        mainFrame.width = sceneRT.width;
        mainFrame.height = sceneRT.height;
        mainFrame.time = elapsed;
        mainFrame.deltaTime = dt;
        renderer.execute(mainFrame);

        // ---- 3. copy scene colour before water touches it - refraction
        // samples what is already behind the surface, never water itself ----
        Rect sceneRect{0, 0, static_cast<s32>(sceneRT.width), static_cast<s32>(sceneRT.height)};
        gpu.blitTarget(refractionRT.target, sceneRT.target, sceneRect, sceneRect, false);
        assets.publishRenderTarget(kRefractionTargetName, refractionRT.color);

        // ---- 4. water, into the same target+depth buffer as the opaque
        // scene, so it depth-tests correctly against it ----
        waterList.setCamera(viewProj, eye);
        waterList.clear();
        waterList.submit(waterMesh, *assets.getMesh(waterMesh), waterModel, &waterMaterial, 1);
        waterList.sort();

        FrameContext waterFrame = mainFrame;
        waterFrame.list = &waterList;
        waterFrame.reflectionViewProj = reflectViewProj;
        if (showReflection)
            waterPass.execute(waterFrame);

        // ---- 5. present: blit the composited scene to the screen ----
        ClearValue screenClear;
        screenClear.bits = ClearColor;
        gpu.setTarget({}, screenClear);
        Rect screenRect{0, 0, w, h};
        gpu.blitTarget({}, sceneRT.target, screenRect, sceneRect, false);

        // ---- ui ----
        ImGui::Begin("Radion WaterDemo");
        ImGui::Text("%d FPS", window.getFPS());
        ImGui::Text("reflection target %ux%u", reflectionRT.width, reflectionRT.height);
        ImGui::Text("scene target      %ux%u", sceneRT.width, sceneRT.height);
        ImGui::SliderFloat("camera distance", &distance, 4.0f, 40.0f);
        ImGui::Checkbox("draw water (reflection+refraction)", &showReflection);
        ImGui::End();

        engine.flip();
    }

    waterPass.shutdown();
    reflectionRT.destroy();
    sceneRT.destroy();
    refractionRT.destroy();

    for (DemoObject& object : objects)
        materials.release(object.material);
    materials.release(waterMaterial);

    engine.shutdown();
    return 0;
}

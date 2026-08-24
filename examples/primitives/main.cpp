#include "PCH.h"

#include "AssetManager.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Log.h"
#include "MaterialManager.h"
#include "Profiler.h"
#include "RenderList.h"
#include "Renderer.h"
#include "Timer.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;

namespace
{

constexpr u32 kKindCount = 7;

// Stands in for the scene node that does not exist yet. Holds a kind index,
// not a mesh: many objects share the same few meshes, which is what gives the
// sort something to group.
struct DemoObject
{
    u32 kind = 0;
    glm::mat4 model = glm::mat4(1.0f);
};

Material makeUnlit(const glm::vec3& color)
{
    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    return material;
}

// A `side` x `side` grid, cycling through the kinds so the sort has real runs
// to group.
void respawn(std::vector<DemoObject>& objects, int side, f32 spacing)
{
    objects.clear();
    objects.reserve(static_cast<usize>(side) * static_cast<usize>(side));

    const f32 origin = -0.5f * spacing * (side - 1);
    u32 kind = 0;
    for (int z = 0; z < side; ++z)
    {
        for (int x = 0; x < side; ++x)
        {
            DemoObject object;
            object.kind = kind % kKindCount;
            object.model = glm::translate(
                glm::mat4(1.0f), glm::vec3(origin + x * spacing, 1.0f, origin + z * spacing));
            objects.push_back(object);
            ++kind;
        }
    }
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion PrimitivesDemo";
    if (!engine.initialize(config))
        return 1;

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "assets"
#endif
    FileSystem::getSingleton().addSearchPath(RADION_ASSET_DIR);

    GPU& gpu = engine.getGPU();
    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();

    // One mesh and one material per kind, shared by every object of that kind.
    MeshHandle meshes[kKindCount] = {
        assets.createBox(glm::vec3(1.4f)),
        assets.createSphere(0.8f),
        assets.createCylinder(0.6f, 1.4f),
        assets.createCone(0.7f, 1.5f),
        assets.createCapsule(0.45f, 0.8f),
        assets.createTorus(0.7f, 0.25f),
        assets.createHillsPlane(2.0f, 2.0f, 6, 6, "textures/terrain-heightmap.png", 0.8f),
    };

    Material kindMaterials[kKindCount] = {
        makeUnlit(glm::vec3(0.9f, 0.3f, 0.2f)), makeUnlit(glm::vec3(0.2f, 0.6f, 0.9f)),
        makeUnlit(glm::vec3(0.9f, 0.8f, 0.2f)), makeUnlit(glm::vec3(0.6f, 0.3f, 0.9f)),
        makeUnlit(glm::vec3(0.2f, 0.9f, 0.4f)), makeUnlit(glm::vec3(0.9f, 0.5f, 0.7f)),
        makeUnlit(glm::vec3(0.5f, 0.7f, 0.3f)),
    };

    for (u32 i = 0; i < kKindCount; ++i)
    {
        if (!meshes[i].valid())
        {
            Log::error("PrimitivesDemo: primitive %u failed to upload", i);
            return 1;
        }

        // Nothing here is animated, so one sync covers the whole run.
        materials.resolvePipeline(kindMaterials[i], assets.getMesh(meshes[i])->colorLayout);
        materials.sync(kindMaterials[i]);
    }

    const MeshHandle groundMesh = assets.createPlane(600.0f, 600.0f, 8, 8, 60.0f);
    Material groundMaterial = makeUnlit(glm::vec3(1.0f));

    // Proof that a textured material draws end to end: no real asset in
    // assets/ yet, so this is the checkerboard AssetManager falls back to on
    // a missing file - loud on purpose, easy to tell apart from flat colour.
    SamplerDesc samplerDesc;
    samplerDesc.filter = Filter::Anisotropic;
    samplerDesc.anisotropy = 16.0f; // clamped to caps.maxAnisotropy by the backend
    groundMaterial.textures[SlotAlbedo].texture = assets.getDefaultTexture();
    groundMaterial.textures[SlotAlbedo].sampler = assets.getSampler(samplerDesc);

    materials.resolvePipeline(groundMaterial, assets.getMesh(groundMesh)->colorLayout);
    materials.sync(groundMaterial);

    int side = 40;
    f32 spacing = 3.0f;
    std::vector<DemoObject> objects;
    respawn(objects, side, spacing);

    RenderList renderList;
    Renderer renderer;
    if (!renderer.addDefaultPasses())
        return 1;

    f32 orbit = 0.0f;
    f32 elapsed = 0.0f;
    f32 distance = 120.0f;
    f32 collectMs = 0.0f;
    f32 sortMs = 0.0f;
    bool cullingEnabled = true;
    bool spin = true;
    bool showDebugBounds = false;
    bool showDebugGrid = false;
    bool showNormals = false;
    bool showTangents = false;
    bool showPickedTriangle = false;
    s32 selectedObject = -1;
    int aspectMode = static_cast<int>(AspectMode::Window);
    int fitMode = static_cast<int>(FitMode::Letterbox);

    while (engine.update())
    {
        Platform::Window& window = engine.getWindow();
        int width = 0, height = 0;
        window.getDrawableSize(width, height);
        PresentationSettings presentationSettings;
        presentationSettings.aspect = static_cast<AspectMode>(aspectMode);
        presentationSettings.fit = static_cast<FitMode>(fitMode);
        const PresentationView presentation = computePresentation(
            presentationSettings, static_cast<u32>(width), static_cast<u32>(height));
        const f32 aspect = presentation.aspect;

        const f32 dt = 1.0f / 60.0f;
        elapsed += dt;
        if (spin)
            orbit += dt * 0.15f;

        const glm::vec3 eye(std::cos(orbit) * distance, distance * 0.45f,
                            std::sin(orbit) * distance);
        const glm::mat4 projection = glm::perspective(glm::radians(60.0f), aspect, 0.5f, 4000.0f);
        const glm::mat4 view =
            glm::lookAt(eye, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::mat4 viewProj = projection * view;

        if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const glm::vec2 mouse = Input::getMousePosition();
            const f32 mouseX = mouse.x * static_cast<f32>(width) /
                               static_cast<f32>(glm::max(1, window.getWidth()));
            const f32 mouseY = mouse.y * static_cast<f32>(height) /
                               static_cast<f32>(glm::max(1, window.getHeight()));
            const Rect& rect = presentation.rect;
            const bool inside = mouseX >= rect.x && mouseY >= rect.y &&
                                mouseX < rect.x + rect.width && mouseY < rect.y + rect.height;
            selectedObject = -1;
            if (inside)
            {
                const Ray worldRay = rayFromScreen(mouseX - rect.x, mouseY - rect.y,
                                                   static_cast<f32>(rect.width),
                                                   static_cast<f32>(rect.height),
                                                   glm::inverse(viewProj));
                f32 nearest = 3.402823466e+38F;
                for (usize i = 0; i < objects.size(); ++i)
                {
                    const DemoObject& object = objects[i];
                    const Mesh* mesh = assets.getMesh(meshes[object.kind]);
                    if (!mesh)
                        continue;

                    const glm::mat4 inverseModel = glm::inverse(object.model);
                    Ray localRay;
                    localRay.origin = glm::vec3(inverseModel * glm::vec4(worldRay.origin, 1.0f));
                    localRay.direction = glm::normalize(
                        glm::vec3(inverseModel * glm::vec4(worldRay.direction, 0.0f)));
                    f32 localDistance = 0.0f;
                    if (!localRay.intersects(mesh->bounds, localDistance))
                        continue;

                    const glm::vec3 localHit = localRay.at(localDistance);
                    const glm::vec3 worldHit =
                        glm::vec3(object.model * glm::vec4(localHit, 1.0f));
                    const f32 worldDistance = glm::length(worldHit - worldRay.origin);
                    if (worldDistance < nearest)
                    {
                        nearest = worldDistance;
                        selectedObject = static_cast<s32>(i);
                    }
                }
            }
        }

        // ---- collect ----
        {
            RADION_PROFILE_SCOPE("Primitive collect");
            Timer collectTimer;
            renderList.clear();

            // Culling off keeps the real camera for drawing but gives the list a
            // frustum nothing falls outside of, so the full build+sort cost shows.
            renderList.setCamera(cullingEnabled ? viewProj : glm::mat4(1.0f), eye);

            if (const Mesh* mesh = assets.getMesh(groundMesh))
                renderList.submit(groundMesh, *mesh, glm::mat4(1.0f), &groundMaterial, 1);

            for (const DemoObject& object : objects)
            {
                const Mesh* mesh = assets.getMesh(meshes[object.kind]);
                if (!mesh)
                    continue;
                renderList.submit(meshes[object.kind], *mesh, object.model,
                                  &kindMaterials[object.kind], 1);
            }
            collectTimer.tick();
            collectMs = collectTimer.getDeltaTime() * 1000.0f;
        }

        {
            RADION_PROFILE_SCOPE("Render sort");
            Timer sortTimer;
            renderList.sort();
            sortTimer.tick();
            sortMs = sortTimer.getDeltaTime() * 1000.0f;
        }

        // Only the clear happens here - binding the target and its viewport
        // is each technique's own job (see ForwardPass::execute), so a pass
        // rendering into its own target later does not inherit this one.
        ClearValue clear;
        clear.bits = ClearColor | ClearDepth;
        clear.color[0] = 0.05f;
        clear.color[1] = 0.06f;
        clear.color[2] = 0.08f;
        gpu.setTarget({}, clear);

        FrameContext frame;
        frame.list = &renderList;
        frame.view = view;
        frame.projection = projection;
        frame.viewProjection = viewProj;
        frame.cameraPosition = eye;
        frame.viewport.x = static_cast<f32>(presentation.rect.x);
        frame.viewport.y = static_cast<f32>(presentation.rect.y);
        frame.viewport.width = static_cast<f32>(presentation.rect.width);
        frame.viewport.height = static_cast<f32>(presentation.rect.height);
        frame.width = static_cast<u32>(presentation.rect.width);
        frame.height = static_cast<u32>(presentation.rect.height);
        frame.time = elapsed;
        frame.deltaTime = dt;
        if (showDebugBounds)
        {
            const usize debugCount = glm::min<usize>(objects.size(), 128);
            for (usize i = 0; i < debugCount; ++i)
            {
                const DemoObject& object = objects[i];
                const Mesh* mesh = assets.getMesh(meshes[object.kind]);
                if (mesh)
                    DebugDraw().box(transformAABB(mesh->bounds, object.model), Color::Yellow);
            }
            DebugDraw().axis(glm::mat4(1.0f), 3.0f);
        }
        if (showDebugGrid)
            DebugDraw().grid(0.01f, 100, spacing, true);
        if ((showNormals || showTangents) && !objects.empty())
        {
            u8 flags = 0;
            if (showNormals)
                flags |= DebugVectorsNormal;
            if (showTangents)
                flags |= DebugVectorsTangent;
            const DemoObject& object = objects.front();
            DebugDraw().meshVectors(meshes[object.kind], object.model, 0.3f, flags);
        }
        if (showPickedTriangle)
        {
            const glm::vec3 a(-1.5f, 2.0f, 0.0f);
            const glm::vec3 b(1.5f, 2.0f, 0.0f);
            const glm::vec3 c(0.0f, 4.0f, 0.0f);
            DebugDraw().pickedTriangle(a, b, c, (a + b + c) / 3.0f, 0.75f);
        }
        if (selectedObject >= 0 && static_cast<usize>(selectedObject) < objects.size())
        {
            const DemoObject& selected = objects[static_cast<usize>(selectedObject)];
            const Mesh* mesh = assets.getMesh(meshes[selected.kind]);
            if (mesh)
            {
                DebugDraw().outline(meshes[selected.kind], selected.model, Color::Orange, 3.0f);
                DebugDraw().box(transformAABB(mesh->bounds, selected.model), Color::Yellow);
            }
        }
        renderer.execute(frame);

        // ---- ui ----
        const RenderListStats& stats = renderList.stats();
        const GPUStats& gpuStats = gpu.stats();

        ImGui::Begin("Radion");
        ImGui::Text("%d FPS", window.getFPS());
        ImGui::Separator();

        ImGui::Text("objects    %zu", objects.size() + 1);
        ImGui::Text("submitted  %u", stats.submitted);
        ImGui::Text("culled     %u mesh / %u submesh", stats.culledMeshes, stats.culledSubmeshes);
        ImGui::Text("packets    %u", stats.packets);
        ImGui::Separator();

        ImGui::Text("collect    %.3f ms", static_cast<double>(collectMs));
        ImGui::Text("sort       %.3f ms", static_cast<double>(sortMs));
        ImGui::Text("packet     %zu bytes", sizeof(RenderPacket));
        ImGui::Separator();

        ImGui::Text("draws      %u", gpuStats.drawCalls);
        ImGui::Text("triangles  %u", gpuStats.triangles);
        ImGui::Text("pipe/targ  %u / %u", gpuStats.pipelineSwitches, gpuStats.targetSwitches);
        ImGui::Separator();

        if (ImGui::SliderInt("grid side", &side, 1, 200))
            respawn(objects, side, spacing);
        if (ImGui::SliderFloat("spacing", &spacing, 1.5f, 8.0f))
            respawn(objects, side, spacing);
        ImGui::SliderFloat("distance", &distance, 20.0f, 900.0f);
        ImGui::Checkbox("frustum culling", &cullingEnabled);
        ImGui::SameLine();
        ImGui::Checkbox("spin", &spin);
        ImGui::Checkbox("debug bounds", &showDebugBounds);
        ImGui::SameLine();
        ImGui::Checkbox("debug grid", &showDebugGrid);
        ImGui::Checkbox("normals", &showNormals);
        ImGui::SameLine();
        ImGui::Checkbox("tangents", &showTangents);
        ImGui::SameLine();
        ImGui::Checkbox("picked triangle", &showPickedTriangle);
        ImGui::Text("selected   %d", selectedObject);
        static const char* aspectNames[] = {"Window", "16:9", "16:10", "4:3", "21:9", "1:1"};
        static const char* fitNames[] = {"Stretch", "Letterbox", "Crop"};
        ImGui::Combo("aspect", &aspectMode, aspectNames,
                     static_cast<int>(AspectMode::Ratio1x1) + 1);
        ImGui::Combo("fit", &fitMode, fitNames, static_cast<int>(FitMode::Crop) + 1);

        for (usize i = 0; i < renderer.count(); ++i)
        {
            RenderTechnique* technique = renderer.at(i);
            bool enabled = technique->isEnabled();
            if (ImGui::Checkbox(technique->name(), &enabled))
                technique->setEnabled(enabled);
        }
        ImGui::End();

        engine.flip(&renderList);
    }

    renderer.shutdown();

    for (Material& material : kindMaterials)
        materials.release(material);
    materials.release(groundMaterial);

    engine.shutdown();
    return 0;
}

// CastlePathfind - navmesh pathfinding over a level authored in the editor.
//
// The walkable surface is generated from the level's own triangles (Recast),
// and routes are queried across it (Detour) - nothing is placed by hand, so
// a path can never cut through a wall or hang in mid-air the way a
// hand-placed waypoint graph linked by line of sight does.
//
// The level's CPU triangles are read once and consumed by the navmesh build,
// which keeps only the (much smaller) walkable surface - the source
// triangles are not held alongside it.

#include "PCH.h"

#include "AI.h"
#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "NavMesh.h"
#include "Profiler.h"
#include "Scene.h"
#include "SceneSerializer.h"

#include <imgui.h>
#include <string>
#include <vector>

using namespace Radion;

namespace
{

const char* kDefaultScene = "/media/projectos/projects/cpp/Radion/teste/Scenes/path.scene.json";

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

} // namespace

int main(int argc, char** argv)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Castle Pathfind - Recast navmesh + Detour";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    const std::string sceneFile = argc > 1 ? argv[1] : kDefaultScene;
    SceneSerializer serializer;
    SceneLoadResult loadResult;
    // Same bundle the editor's Save writes into the file - without it the
    // scene's own post-process/shadow/sky settings are read and discarded.
    const SceneRenderSettings renderSettings = engine.sceneManager().renderSettings();
    if (!serializer.load(sceneFile, scene, loadResult, &renderSettings) || !loadResult.success())
    {
        Log::error("CastlePathfind: could not load '%s'", sceneFile.c_str());
        return 1;
    }

    Camera* camera = scene.activeCamera();
    if (!camera)
    {
        Log::error("CastlePathfind: '%s' has no active camera", sceneFile.c_str());
        return 1;
    }
    GameObject* cameraObject = camera->owner();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(12.0f);
    controller->setLookButton(RIGHT);

    // Global transforms are only up to date once the scene has been stepped -
    // reading globalTransform() straight off the loader would bake stale
    // matrices into the navmesh.
    scene.update(0.0f);

    GameObject* levelObject = scene.findGameObject("castel");
    MeshRenderer* levelRenderer = levelObject ? levelObject->getComponent<MeshRenderer>() : nullptr;
    if (!levelRenderer)
    {
        Log::error("CastlePathfind: '%s' has no 'castel' object with a MeshRenderer",
                   sceneFile.c_str());
        return 1;
    }

    MeshData levelData;
    if (!assets.buildMeshData(assets.meshDesc(levelRenderer->mesh()), levelData) ||
        levelData.indices.size() < 3)
    {
        Log::error("CastlePathfind: could not read the level's mesh data");
        return 1;
    }
    const glm::mat4 levelTransform = levelObject->globalTransform();
    for (glm::vec3& position : levelData.positions)
        position = glm::vec3(levelTransform * glm::vec4(position, 1.0f));

    // Recast wants signed indices; the mesh stores unsigned.
    std::vector<s32> navIndices(levelData.indices.begin(), levelData.indices.end());
    const s32 triangleCount = static_cast<s32>(navIndices.size() / 3);

    AI::NavMeshConfig navConfig;
    AI::NavMesh navMesh;
    const auto rebuildNavMesh = [&]()
    {
        const bool built =
            navMesh.build(&levelData.positions[0].x, static_cast<s32>(levelData.positions.size()),
                          navIndices.data(), triangleCount, navConfig);
        Log::info("CastlePathfind: navmesh %s (%zu debug triangles)", built ? "built" : "FAILED",
                  navMesh.debugTriangles().size() / 3);
        return built;
    };
    rebuildNavMesh();

    // The agent: a ball walking the surface. Its route is the navmesh's own
    // corner list, followed one corner at a time.
    const MeshHandle ballMesh = assets.createSphere(0.5f, 20, 16);
    GameObject* ballObject = scene.createGameObject("PathfindBall");
    if (MeshRenderer* renderer = ballObject->addComponent<MeshRenderer>(ballMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.95f, 0.35f, 0.12f), 0.35f));

    glm::vec3 agentPosition(0.0f);
    if (!navMesh.nearestPoint(cameraObject->globalPosition(), agentPosition,
                              glm::vec3(200.0f, 200.0f, 200.0f)))
        agentPosition = glm::vec3(0.0f);
    ballObject->setPosition(agentPosition);

    std::vector<glm::vec3> path;
    usize pathCorner = 0;
    glm::vec3 goal = agentPosition;
    bool goalOnMesh = false;
    f32 repathTimer = 0.0f;

    f32 agentSpeed = 6.0f;
    f32 repathInterval = 0.25f;
    bool followCamera = true;
    bool showNavMesh = true;
    bool showPath = true;
    bool paused = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // The goal is the camera projected DOWN onto the walkable surface -
        // the camera itself flies, and a flying point is not somewhere a
        // ground agent can ever stand.
        repathTimer -= deltaTime;
        const bool repathDue = !paused && repathTimer <= 0.0f;

        // Snapping the camera onto the surface is a navmesh query like any
        // other - only worth paying for when the route is about to be
        // recomputed from it, not on every frame that merely draws.
        if (followCamera && repathDue)
        {
            RADION_PROFILE_SCOPE("navmesh nearestPoint");
            glm::vec3 snapped;
            goalOnMesh = navMesh.nearestPoint(cameraObject->globalPosition(), snapped,
                                              glm::vec3(4.0f, 30.0f, 4.0f));
            if (goalOnMesh)
                goal = snapped;
        }

        if (repathDue)
        {
            RADION_PROFILE_SCOPE("navmesh findPath");
            repathTimer = repathInterval;
            std::vector<glm::vec3> fresh;
            if (navMesh.findPath(agentPosition, goal, fresh) && fresh.size() > 1)
            {
                path = fresh;
                pathCorner = 1; // [0] is where the agent already stands
            }
            else
                path.clear();
        }

        if (!paused && pathCorner < path.size())
        {
            glm::vec3 toCorner = path[pathCorner] - agentPosition;
            const f32 distance = glm::length(toCorner);
            if (distance <= 0.25f)
                ++pathCorner;
            else
            {
                agentPosition += (toCorner / distance) * glm::min(agentSpeed * deltaTime, distance);
                ballObject->setPosition(agentPosition);
            }
        }

        scene.update(deltaTime);

        DebugDraw3D& debug = DebugDraw();
        if (showNavMesh)
        {
            RADION_PROFILE_SCOPE("navmesh debug draw");
            const std::vector<glm::vec3>& triangles = navMesh.debugTriangles();
            const glm::vec3 lift(0.0f, 0.05f, 0.0f);
            for (usize i = 0; i + 2 < triangles.size(); i += 3)
            {
                debug.line(triangles[i] + lift, triangles[i + 1] + lift, Color(60, 170, 220, 130));
                debug.line(triangles[i + 1] + lift, triangles[i + 2] + lift, Color(60, 170, 220, 130));
                debug.line(triangles[i + 2] + lift, triangles[i] + lift, Color(60, 170, 220, 130));
            }
        }
        if (showPath && path.size() > 1)
        {
            const glm::vec3 lift(0.0f, 0.3f, 0.0f);
            for (usize i = 0; i + 1 < path.size(); ++i)
                debug.line(path[i] + lift, path[i + 1] + lift, Color(255, 190, 40, 255), false);
            debug.line(agentPosition + lift, goal + lift, Color(90, 200, 255, 160), false);
        }

        engine.render(scene);

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(400, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Castle Pathfind");
        ImGui::TextWrapped("Walkable surface generated from the level mesh (Recast), routed with "
                           "Detour. Nothing is hand-placed.");
        ImGui::Separator();
        if (navMesh.valid())
            ImGui::Text("navmesh: %zu triangles", navMesh.debugTriangles().size() / 3);
        else
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "navmesh: FAILED to build");
        ImGui::Text("route: %zu corners%s", path.size(), path.empty() ? "  (no route)" : "");
        ImGui::Text("goal on the surface: %s", goalOnMesh ? "yes" : "no (camera too far up)");

        if (ImGui::CollapsingHeader("Agent", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("goal follows the camera", &followCamera);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The camera position dropped onto the walkable surface - fly "
                                  "somewhere and the ball walks to underneath you.");
            ImGui::SliderFloat("speed", &agentSpeed, 0.5f, 25.0f);
            ImGui::SliderFloat("repath interval", &repathInterval, 0.05f, 2.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Seconds between route queries. Lower reacts faster to a moving "
                                  "goal and costs more per second.");
            ImGui::Checkbox("paused", &paused);
            if (ImGui::Button("teleport to the goal"))
            {
                agentPosition = goal;
                ballObject->setPosition(agentPosition);
                path.clear();
            }
        }

        if (ImGui::CollapsingHeader("Navmesh build"))
        {
            ImGui::TextWrapped("These describe the agent the surface is built FOR. Changing one "
                               "rebuilds it.");
            bool dirty = false;
            dirty |= ImGui::SliderFloat("cell size", &navConfig.cellSize, 0.05f, 1.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Voxel width. Smaller hugs the geometry closer and costs more "
                                  "to build.");
            dirty |= ImGui::SliderFloat("cell height", &navConfig.cellHeight, 0.05f, 1.0f);
            dirty |= ImGui::SliderFloat("agent height", &navConfig.agentHeight, 0.5f, 5.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Headroom needed. Anything lower than this is not walkable.");
            dirty |= ImGui::SliderFloat("agent radius", &navConfig.agentRadius, 0.0f, 3.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The surface is eroded by this, so the agent's own body never "
                                  "clips a wall it walks beside.");
            dirty |= ImGui::SliderFloat("max climb", &navConfig.agentMaxClimb, 0.05f, 3.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Step height. A staircase only connects when its steps are "
                                  "under this.");
            dirty |= ImGui::SliderFloat("max slope", &navConfig.agentMaxSlope, 5.0f, 80.0f);
            if (ImGui::Button("rebuild navmesh") || dirty)
            {
                rebuildNavMesh();
                path.clear();
            }
        }

        if (ImGui::CollapsingHeader("Debug draw", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("navmesh surface", &showNavMesh);
            ImGui::Checkbox("route", &showPath);
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

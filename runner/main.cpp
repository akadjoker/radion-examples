#include "PCH.h"

#include "Engine.h"
#include "FileSystem.h"
#include "Log.h"
#include "Scene.h"
#include "SceneSerializer.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

using namespace Radion;

namespace
{

struct LaunchTarget
{
    std::filesystem::path scene;
    std::filesystem::path projectRoot;
    std::filesystem::path assetRoot;
    std::vector<std::filesystem::path> extraSearchPaths;
};

void printUsage(const char* executable)
{
    std::fprintf(stderr, "Usage: %s <scene.scene.json | project.radion.json | project-directory>\n",
                 executable);
}

bool readProject(const std::filesystem::path& manifestPath, LaunchTarget& target)
{
    std::ifstream file(manifestPath);
    if (!file)
    {
        Log::error("Runner: could not open project '%s'", manifestPath.string().c_str());
        return false;
    }

    nlohmann::json manifest;
    try
    {
        file >> manifest;
    }
    catch (const std::exception& error)
    {
        Log::error("Runner: invalid project manifest '%s': %s", manifestPath.string().c_str(),
                   error.what());
        return false;
    }

    if (manifest.value("format", std::string()) != "radion-project")
    {
        Log::error("Runner: '%s' is not a radion-project manifest", manifestPath.string().c_str());
        return false;
    }

    const std::string activeScene = manifest.value("activeScene", std::string());
    if (activeScene.empty() || std::filesystem::path(activeScene).is_absolute() ||
        activeScene.find("..") != std::string::npos)
    {
        Log::error("Runner: project has no safe activeScene");
        return false;
    }

    target.projectRoot = manifestPath.parent_path();
    target.scene = target.projectRoot / std::filesystem::path(activeScene);

    const std::string assetRoot = manifest.value("assetRoot", std::string("Assets"));
    if (assetRoot.empty() || std::filesystem::path(assetRoot).is_absolute() ||
        assetRoot.find("..") != std::string::npos)
        return false;
    target.assetRoot = target.projectRoot / std::filesystem::path(assetRoot);

    const auto searchPaths = manifest.find("searchPaths");
    if (searchPaths != manifest.end() && searchPaths->is_array())
        for (const nlohmann::json& value : *searchPaths)
            if (value.is_string() && !value.get<std::string>().empty())
                target.extraSearchPaths.emplace_back(value.get<std::string>());

    return true;
}

bool resolveTarget(const std::string& argument, LaunchTarget& target)
{
    std::filesystem::path input = std::filesystem::absolute(argument);
    std::error_code error;
    if (std::filesystem::is_directory(input, error))
        input /= "project.radion.json";

    if (input.filename() == "project.radion.json")
        return readProject(input, target);

    if (!std::filesystem::is_regular_file(input, error))
    {
        Log::error("Runner: scene or project not found: '%s'", argument.c_str());
        return false;
    }

    target.scene = input;
    target.projectRoot = input.parent_path();
    target.assetRoot = target.projectRoot / "Assets";
    return true;
}

void addSearchPaths(const LaunchTarget& target)
{
    FileSystem& files = FileSystem::getSingleton();
    const auto addIfDirectory = [&files](const std::filesystem::path& path)
    {
        std::error_code error;
        if (std::filesystem::is_directory(path, error))
            files.addSearchPath(path.string());
    };

    addIfDirectory(target.assetRoot);
    addIfDirectory(target.projectRoot);
    for (const auto& path : target.extraSearchPaths)
        addIfDirectory(path.is_absolute() ? path : target.projectRoot / path);

    // A scene launched directly from the repository still needs the engine's
    // built-in assets, while a project keeps its own paths above.
    addIfDirectory(std::filesystem::path(RADION_ASSET_DIR));
    addIfDirectory(std::filesystem::path(RADION_ASSET_DIR) / "shaders");
    addIfDirectory(std::filesystem::path(RADION_ASSET_DIR) / "textures");
    addIfDirectory(std::filesystem::path(RADION_ASSET_DIR) / "models");
}

void logDiagnostics(const SceneLoadResult& result)
{
    for (const SceneDiagnostic& diagnostic : result.diagnostics)
    {
        if (diagnostic.severity == SceneDiagnosticSeverity::Error)
            Log::error("Runner: %s: %s", diagnostic.jsonPath.c_str(), diagnostic.message.c_str());
        else
            Log::warning("Runner: %s: %s", diagnostic.jsonPath.c_str(), diagnostic.message.c_str());
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        printUsage(argv[0]);
        return 2;
    }

    LaunchTarget target;
    if (!resolveTarget(argv[1], target))
        return 2;
    addSearchPaths(target);

    Engine engine;
    EngineConfig config;
    config.title = "Radion Runner";
    if (!engine.initialize(config))
        return 1;

    SceneLoadResult result;
    if (!engine.sceneManager().load(target.scene.string(), result))
    {
        logDiagnostics(result);
        engine.shutdown();
        return 1;
    }
    logDiagnostics(result);

    Scene* scene = engine.activeScene();
    if (!scene || !scene->activeCamera())
    {
        Log::error("Runner: scene '%s' has no active camera", target.scene.string().c_str());
        engine.shutdown();
        return 1;
    }

    scene->rebuildStaticIndex();
    Log::info("Runner: loaded '%s' (%zu objects, %zu renderables, %zu cameras, %zu lights)",
              target.scene.string().c_str(), scene->gameObjectCount(), scene->renderableCount(),
              scene->cameraCount(), scene->lightCount());
    Log::info("Runner: running scene components from the serialized file");
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        scene->update(deltaTime);
        engine.sky().updateSun();
        engine.render(*scene);
        engine.flip();
    }

    engine.shutdown();
    return 0;
}

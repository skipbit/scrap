#include "command/Application.h"
#include "command/BuiltinCommandResolver.h"
#include "command/DefaultHelpRenderer.h"
#include "command/DefaultVersionRenderer.h"
#include "command/ExternalCommandResolver.h"
#include "command/HelpRenderer.h"
#include "command/MetadataProtocolDescriber.h"
#include "command/ProjectCommandResolver.h"
#include "command/RuntimeEnvironment.h"
#include "command/StubScriptsReader.h"
#include "command/VersionRenderer.h"
#include "command/driver/CLI11ParserAdapter.h"
#include "command/driver/CurrentEnvironment.h"
#include "project/driver/DiskProjectFileSystem.h"

#include <cstddef>
#include <exception>
#include <iostream>
#include <memory>
#include <span>

using namespace scrap::Command;

/**
 * Composition root: wires the CLI parser, renderers, and command resolvers
 * together and dispatches to Application::run().
 */
int main(int argc, char* argv[])
{
    try {
        const RuntimeEnvironment env = currentRuntimeEnvironment();

        auto helpRenderer = std::make_unique<DefaultHelpRenderer>();
        auto versionRenderer = std::make_unique<DefaultVersionRenderer>();
        HelpRenderer& helpRef = *helpRenderer;
        VersionRenderer& versionRef = *versionRenderer;

        scrap::Project::DiskProjectFileSystem fileSystem;

        Application app(std::make_unique<CLI11ParserAdapter>(), std::move(helpRenderer), std::move(versionRenderer));
        app.addResolver(std::make_unique<BuiltinCommandResolver>(helpRef, versionRef, fileSystem));
        app.addResolver(std::make_unique<ExternalCommandResolver>(std::make_unique<MetadataProtocolDescriber>()));
        app.addResolver(std::make_unique<ProjectCommandResolver>(std::make_unique<StubScriptsReader>()));

        return app.run(std::span<const char* const>{ argv, static_cast<size_t>(argc) }, env);
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    }
}

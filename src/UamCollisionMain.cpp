#include "UamCollisionFile.h"
#include "UamCollisionExport.h"

#include <csignal>
#include <exception>
#include <iostream>
#include <span>

namespace {

using uam::collision::ExportStatus;

volatile std::sig_atomic_t cancelled = 0;

void Stop(int) { cancelled = 1; }

int Usage(std::ostream &out, int status) {
    out << "UamCollisionExport list COOKED_DIRECTORY\n"
           "UamCollisionExport export COOKED_DIRECTORY /Game/MAP OUTPUT_DIRECTORY"
           " [--global] [--single-level]\n"
           "UamCollisionExport validate FILE\n";
    return status;
}

std::filesystem::path Path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

int ExitCode(ExportStatus status) {
    switch (status) {
    case ExportStatus::Complete:
        return 0;
    case ExportStatus::Partial:
        return 10;
    case ExportStatus::InputError:
        return 3;
    case ExportStatus::Empty:
        return 4;
    case ExportStatus::ValidationError:
        return 5;
    case ExportStatus::OutputError:
        return 6;
    case ExportStatus::Cancelled:
        return 130;
    case ExportStatus::InternalError:
        return 8;
    }
    return 8;
}

int Run(std::span<const std::string> arguments) {
    if (arguments.empty() || arguments.front() == "--help") {
        return Usage(std::cout, 0);
    }
    if (arguments.size() == 2 && arguments.front() == "list") {
        std::vector<std::string> levels;
        std::string error;
        if (!uam::collision::ListLevels(Path(arguments[1]), levels, error)) {
            std::cerr << error << '\n';
            return 3;
        }
        for (const auto &level : levels) {
            std::cout << level << '\n';
        }
        return 0;
    }
    if (arguments.size() == 2 && arguments.front() == "validate") {
        uam::collision::file::Scene scene;
        std::string error;
        if (!uam::collision::file::Load(Path(arguments[1]), scene, error)) {
            std::cerr << error << '\n';
            return 5;
        }
        std::cout << "version=" << scene.formatVersion << " meshes=" << scene.meshes.size()
                  << " instances=" << scene.instances.size() << '\n';
        return 0;
    }
    if (arguments.size() < 4 || arguments.size() > 6 || arguments.front() != "export") {
        return Usage(std::cerr, 2);
    }

    uam::collision::ExportOptions options;
    for (const auto &option : arguments.subspan(4)) {
        if (option == "--global" && options.region == uam::collision::Region::China) {
            options.region = uam::collision::Region::Global;
        } else if (option == "--single-level" && !options.singleLevel) {
            options.singleLevel = true;
        } else {
            return Usage(std::cerr, 2);
        }
    }
    std::signal(SIGINT, Stop);
    std::signal(SIGTERM, Stop);
    options.cancelled = [] { return cancelled != 0; };
    const auto result =
        uam::collision::ExportMap(Path(arguments[1]), arguments[2], Path(arguments[3]), options);
    if (result.status == ExportStatus::Complete || result.status == ExportStatus::Partial) {
        const auto utf8 = result.collisionFile.u8string();
        std::cout << std::string(utf8.begin(), utf8.end()) << " meshes=" << result.meshes
                  << " instances=" << result.instances << " skipped=" << result.skipped << '\n';
    } else {
        std::cerr << result.detail << '\n';
    }
    return ExitCode(result.status);
}

}

#if defined(_WIN32)
int wmain(int argc, wchar_t **argv) try {
    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argc - 1));
    for (int i = 1; i < argc; ++i) {
        const auto utf8 = std::filesystem::path(argv[i]).u8string();
        arguments.emplace_back(utf8.begin(), utf8.end());
    }
#else
int main(int argc, char **argv) try {
    const std::vector<std::string> arguments(argv + 1, argv + argc);
#endif
    return Run(arguments);
} catch (const std::exception &exception) {
    std::cerr << exception.what() << '\n';
    return 8;
} catch (...) {
    std::cerr << "Unexpected library failure\n";
    return 8;
}

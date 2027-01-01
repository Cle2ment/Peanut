#pragma once

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>

#ifdef PN_PLATFORM_WINDOWS

#include "Application.h"

namespace Peanut
{

inline int Main(int argc, char** argv)
{
    try
    {
        while (Application::IsRunning())
        {
            std::unique_ptr<Peanut::Application> app{Peanut::CreateApplication(argc, argv)};
            if (!app)
            {
                std::fputs("Peanut: application factory returned null.\n", stderr);
                return EXIT_FAILURE;
            }
            app->Run();
        }
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Peanut: %s\n", error.what());
        return EXIT_FAILURE;
    }
    catch (...)
    {
        std::fputs("Peanut: application terminated with an unknown exception.\n", stderr);
        return EXIT_FAILURE;
    }

    return 0;
}

}

#endif // PN_PLATFORM_WINDOWS

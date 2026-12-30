#pragma once

#include <memory>

#ifdef PN_PLATFORM_WINDOWS

#include "Application.h"

namespace Peanut
{

inline int Main(int argc, char** argv)
{
    while (Application::IsRunning())
    {
        std::unique_ptr<Peanut::Application> app{Peanut::CreateApplication(argc, argv)};
        app->Run();
    }

    return 0;
}

}

#endif // PN_PLATFORM_WINDOWS

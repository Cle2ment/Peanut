#include "Peanut/EntryPoint.h"

#ifdef PN_PLATFORM_WINDOWS

#ifdef PN_DIST

#include <Windows.h>

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hInstPrev, PSTR cmdline, int cmdshow)
{
    return Peanut::Main(__argc, __argv);
}

#else

int main(int argc, char** argv)
{
    return Peanut::Main(argc, argv);
}

#endif // PN_DIST

#endif // PN_PLATFORM_WINDOWS

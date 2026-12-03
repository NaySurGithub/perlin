#pragma once

namespace perlin::platform {
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__OpenBSD__) || defined(__NetBSD__)
    void RegisterDesktopEntry();
#else
    inline void RegisterDesktopEntry() {}
#endif
}

#pragma once

namespace qianzou {
#if defined(__APPLE__)
void initialiseConsoleApp();
#else
inline void initialiseConsoleApp() {}
#endif
}

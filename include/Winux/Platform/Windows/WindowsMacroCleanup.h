#pragma once

#include <windows.h>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif
#ifdef CreateProcess
#undef CreateProcess
#endif
#ifdef CreateMutex
#undef CreateMutex
#endif
#ifdef MoveFile
#undef MoveFile
#endif
#ifdef GetUserName
#undef GetUserName
#endif
#ifdef ReadFile
#undef ReadFile
#endif
#ifdef WriteFile
#undef WriteFile
#endif
// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Blood 0.0.22's ui_linux.h uses file-scope assembly to emit ELF .deplibs.
// Clang emits the same records with its library pragma. Keep the toolkit's
// original header probes and the dependency declarations at each call site.
#include "ui_linux.h"
#undef UI_LINUX_DEP_LIB
#define PLANCK_PRAGMA(x) _Pragma(#x)
#define UI_LINUX_DEP_LIB(name) PLANCK_PRAGMA(comment(lib, name))

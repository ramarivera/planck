// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Desktop-wide shortcuts through org.freedesktop.portal.GlobalShortcuts. GUI thread only.
typedef struct PlanckHotkeyPortal PlanckHotkeyPortal;

// NULL when the desktop doesn't offer the portal. parent names the window the desktop's dialog
// shows over: "x11:XID", or "".
PlanckHotkeyPortal *planck_hotkey_portal_open(const char *parent);
// trigger is an XDG shortcut, such as "CTRL+F3". The desktop may ask the user first, and answers
// later, through planck_hotkey_portal_next: false only means that it refused the request.
bool planck_hotkey_portal_bind(PlanckHotkeyPortal *p, uint32_t id, const char *trigger);
bool planck_hotkey_portal_unbind(PlanckHotkeyPortal *p, uint32_t id);
// The id of a shortcut the user pressed, minus the id of a new one the desktop or the user
// declined, or 0 when nothing is waiting. Never blocks on the user.
int32_t planck_hotkey_portal_next(PlanckHotkeyPortal *p);
void planck_hotkey_portal_close(PlanckHotkeyPortal *p);

// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Wire layouts of the four extensions the picture needs, at the versions it
// binds. Only what it sends and hears is named.
#ifndef PLANCK_WAYLAND_PROTOCOLS_H
#define PLANCK_WAYLAND_PROTOCOLS_H
#include <wayland-client.h>

static const struct wl_interface *wv_none[8];

static const struct wl_message wv_viewport_requests[] = {
    {"destroy", "", wv_none}, {"set_source", "ffff", wv_none}, {"set_destination", "ii", wv_none}};
static const struct wl_interface wv_viewport = {"wp_viewport", 1, 3, wv_viewport_requests, 0, NULL};
static const struct wl_interface *wv_viewport_new[] = {&wv_viewport, &wl_surface_interface};
static const struct wl_message wv_viewporter_requests[] = {
    {"destroy", "", wv_none}, {"get_viewport", "no", wv_viewport_new}};
static const struct wl_interface wv_viewporter = {"wp_viewporter", 1, 2, wv_viewporter_requests, 0, NULL};
enum { VIEWPORTER_GET = 1, VIEWPORT_SIZE = 2 };

static const struct wl_interface *wv_output[] = {&wl_output_interface};
static const struct wl_message wv_feedback_events[] = {
    {"sync_output", "o", wv_output}, {"presented", "uuuuuuu", wv_none}, {"discarded", "", wv_none}};
static const struct wl_interface wv_feedback = {"wp_presentation_feedback", 1, 0, NULL, 3, wv_feedback_events};
static const struct wl_interface *wv_feedback_new[] = {&wl_surface_interface, &wv_feedback};
static const struct wl_message wv_presentation_requests[] = {
    {"destroy", "", wv_none}, {"feedback", "on", wv_feedback_new}};
static const struct wl_message wv_presentation_events[] = {{"clock_id", "u", wv_none}};
static const struct wl_interface wv_presentation = {
    "wp_presentation", 1, 2, wv_presentation_requests, 1, wv_presentation_events};
enum { PRESENTATION_FEEDBACK = 1 };

static const struct wl_interface *wv_buffer_new[] = {&wl_buffer_interface};
static const struct wl_message wv_params_requests[] = {
    {"destroy", "", wv_none}, {"add", "huuuuu", wv_none}, {"create", "iiuu", wv_none}};
static const struct wl_message wv_params_events[] = {{"created", "n", wv_buffer_new}, {"failed", "", wv_none}};
static const struct wl_interface wv_params = {
    "zwp_linux_buffer_params_v1", 3, 3, wv_params_requests, 2, wv_params_events};
static const struct wl_interface *wv_params_new[] = {&wv_params};
static const struct wl_message wv_dmabuf_requests[] = {
    {"destroy", "", wv_none}, {"create_params", "n", wv_params_new}};
static const struct wl_message wv_dmabuf_events[] = {{"format", "u", wv_none}, {"modifier", "3uuu", wv_none}};
static const struct wl_interface wv_dmabuf = {
    "zwp_linux_dmabuf_v1", 3, 2, wv_dmabuf_requests, 2, wv_dmabuf_events};
enum { DMABUF_PARAMS = 1, PARAMS_ADD = 1, PARAMS_CREATE = 2 };

static const struct wl_message wv_colour_requests[] = {
    {"destroy", "", wv_none}, {"set_alpha_mode", "u", wv_none}, {"set_coefficients_and_range", "uu", wv_none},
    {"set_chroma_location", "u", wv_none}};
static const struct wl_interface wv_colour = {
    "wp_color_representation_surface_v1", 1, 4, wv_colour_requests, 0, NULL};
static const struct wl_interface *wv_colour_new[] = {&wv_colour, &wl_surface_interface};
static const struct wl_message wv_colours_requests[] = {
    {"destroy", "", wv_none}, {"get_surface", "no", wv_colour_new}};
static const struct wl_message wv_colours_events[] = {
    {"supported_alpha_mode", "u", wv_none}, {"supported_coefficients_and_ranges", "uu", wv_none}, {"done", "", wv_none}};
static const struct wl_interface wv_colours = {
    "wp_color_representation_manager_v1", 1, 2, wv_colours_requests, 3, wv_colours_events};
enum { COLOURS_GET = 1, COLOUR_COEFFICIENTS = 2, COEFFICIENTS_BT709 = 2, RANGE_LIMITED = 2 };
#endif

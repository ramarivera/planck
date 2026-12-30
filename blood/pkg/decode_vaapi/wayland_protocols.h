// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Wire layouts of the five extensions the picture needs, at the versions it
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

static const struct wl_message wv_description_requests[] = {{"destroy", "", wv_none}};
static const struct wl_message wv_description_events[] = {{"failed", "us", wv_none}, {"ready", "u", wv_none}};
static const struct wl_interface wv_description = {
    "wp_image_description_v1", 1, 1, wv_description_requests, 2, wv_description_events};
static const struct wl_interface *wv_description_new[] = {&wv_description, NULL};
static const struct wl_message wv_creator_requests[] = {
    {"create", "n", wv_description_new}, {"set_tf_named", "u", wv_none}, {"set_tf_power", "u", wv_none},
    {"set_primaries_named", "u", wv_none}};
static const struct wl_interface wv_creator = {
    "wp_image_description_creator_params_v1", 1, 4, wv_creator_requests, 0, NULL};
static const struct wl_message wv_managed_requests[] = {
    {"destroy", "", wv_none}, {"set_image_description", "ou", wv_description_new}};
static const struct wl_interface wv_managed = {
    "wp_color_management_surface_v1", 1, 2, wv_managed_requests, 0, NULL};
static const struct wl_interface *wv_managed_new[] = {&wv_managed, &wl_surface_interface};
static const struct wl_interface *wv_creator_new[] = {&wv_creator};
static const struct wl_message wv_manager_requests[] = {
    {"destroy", "", wv_none}, {"get_output", "no", wv_none}, {"get_surface", "no", wv_managed_new},
    {"get_surface_feedback", "no", wv_none}, {"create_icc_creator", "n", wv_none},
    {"create_parametric_creator", "n", wv_creator_new}};
static const struct wl_message wv_manager_events[] = {
    {"supported_intent", "u", wv_none}, {"supported_feature", "u", wv_none}, {"supported_tf_named", "u", wv_none},
    {"supported_primaries_named", "u", wv_none}, {"done", "", wv_none}};
static const struct wl_interface wv_manager = {
    "wp_color_manager_v1", 1, 6, wv_manager_requests, 5, wv_manager_events};
enum { MANAGER_SURFACE = 2, MANAGER_CREATOR = 5, CREATOR_CREATE = 0, CREATOR_CURVE = 1, CREATOR_PRIMARIES = 3,
    MANAGED_DESCRIBE = 1, FEATURE_PARAMETRIC = 1, CURVE_GAMMA22 = 2, PRIMARIES_SRGB = 1, INTENT_PERCEPTUAL = 0 };
#endif

#pragma once
#include <SDL.h>
#include <filesystem>
#include "json/json.hpp"
namespace plume { class RenderInterface; class RenderDevice; class RenderCommandList; class RenderFramebuffer; }
namespace srw64::ui {
// SDL/window thread owns events, layout and semantic actions. RmlUi and the
// renderer are serialized; layout waits for the previous GPU submission before
// releasing any geometry or textures. No guest memory is read here.
void window_init(SDL_Window*, const std::filesystem::path&);
void update();
bool event(SDL_Event&);
// The on-screen controller's buttons (touch_pad.hpp), in srw64_pad_state()'s bits.
uint32_t touch_buttons();
// The Controls page waits for the next key or button to bind: the host's own keys stand aside.
bool capturing_input();
// Esc on the game picture: the next update asks whether to quit (the same question as the
// settings window's Quit button) instead of the window closing at once.
void ask_quit();
void shutdown();
void render_init(plume::RenderInterface*, plume::RenderDevice*);
// layer: -1 every page; 0 those that belong to the game picture, drawn before a RetroArch
// filter; 1 the rest (settings, notices, the bezel, the frame rate, touch buttons), after it
// (docs/native/bezels-and-filters.md).
bool draw(plume::RenderCommandList*, plume::RenderFramebuffer*, bool name_cover, int layer = -1);
void presented();
void render_shutdown();
// The same on the GL renderer (SRW64_RENDERER=gl): the graphics thread with the GL context
// current, into the bound window framebuffer of width x height pixels.
void render_init_gl();
bool draw_gl(int width, int height, bool name_cover);
// What draw_gl would paint, as a hash (0: nothing), gathered for the draw_gl that follows:
// the graphics thread's question before it draws a frame the screen may already show.
uint64_t probe_gl(int width, int height, bool name_cover);
// The window thread's updates and the render thread's draws since the last call: their waits
// for the UI lock and their work (SRW64_PERF), and the counters start again.
std::string perf_line();
// Whether any page of the shared UI is up (it may change each frame: the screen is redrawn).
// The frame-rate readout does not count: it changes twice a second, as readout_changes() counts.
bool shown();
uint64_t readout_changes();
void render_shutdown_gl();
nlohmann::json tree();
nlohmann::json click(const nlohmann::json&);
nlohmann::json key(const nlohmann::json&);
nlohmann::json type(const nlohmann::json&);
nlohmann::json menu(const nlohmann::json&);
}

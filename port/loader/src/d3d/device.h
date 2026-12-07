#pragma once

#include "d3d/xd3d.h"

#include <d3d9.h>

namespace xd3d {

extern uint8_t *g_dev;        // Xbox device object
extern uint32_t *g_push_base; // push buffer start
extern uint32_t g_push_dwords;
extern int g_width, g_height; // back buffer size

void hle_flush(); // interpret pending inline push-buffer commands
void block_until_vblank(); // D3DDevice_BlockUntilVerticalBlank
void sync_album_front_buffer();
HRESULT reset_presentation(const PresentParameters &parameters);

// Render resolution: host render targets are scale_x() x scale_y() times the Xbox size (--scale; in widescreen
// the Xbox pixels are 4/3 wider than tall, so x is scaled 4/3 more to keep host pixels square).
float scale_x();
float scale_y();
float target_scale_x(); // the bound render target's scale (1 for the small post-processing buffers)
float target_scale_y();
uint32_t host_w(uint32_t xbox_w);
uint32_t host_h(uint32_t xbox_h);
void request_render_change(); // the render-size settings in g_cfg changed (PC SETTINGS): applied after the next Swap
void request_render_rebuild(); // re-create every host target after the next Swap, also at the same render size

// Drawing over the finished frame (the in-game menu, ff2_menu.cpp), on the render thread from D3DDevice_Swap.
namespace ov {
bool begin(int *w, int *h); // render into the window's part of the host back buffer (w x h), alpha blending, fixed
                            // function; every device state is restored by end()
void end();
void recompose();           // the last game frame into the host back buffer again (the game is paused in Swap)
bool present();             // show it; false once the window was closed or the port is exiting
} // namespace ov

} // namespace xd3d

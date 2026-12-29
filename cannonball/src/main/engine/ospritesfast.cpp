/***************************************************************************
    CD32X (V39): the sprite routines that run once per sprite per tick, moved out of osprites.cpp so that the 32X build
    can run them from SDRAM (port/32x/Makefile, FASTOBJS), as V26 did with oroad.cpp.

    Copyright Chris White. See license.txt for more details.
***************************************************************************/
#include "../trackloader.hpp"
#include "engine/oanimseq.hpp"
#include "engine/ocrash.hpp"
#include "engine/oferrari.hpp"
#include "engine/olevelobjs.hpp"
#include "engine/osprites.hpp"
#include "engine/otraffic.hpp"
#include "engine/data/ozoom_lookup.hpp"

#ifdef CB_LINK_TEST                     // the PC tests: sprites that were asked for and left out (port/host_main.cpp, CB_SCAN)
int cb_scan_full = 0, cb_scan_row = 0, cb_scan_pal = 0;
#define SCAN(n) (n)++
#else
#define SCAN(n) ((void)0)
#endif

void OSprites::do_spr_order_shadows(oentry* input)
{
    // LayOut specific fix to avoid memory crash on over populated scenery segments
    if (spr_cnt_main + spr_cnt_shadow >= JUMP_ENTRIES_TOTAL)
    {
        SCAN(cb_scan_full);
        return;
    }

    // Use priority as lookup into table. Assume we're on boundaries of 0x10
    uint16_t priority = (input->priority & 0x1FF) << 4;
    uint8_t bytes_to_copy = sprite_order[priority];

    // Maximum number of bytes we want to copy is 0x10
    if (bytes_to_copy < 0xE)
    {
        bytes_to_copy++;
        sprite_order[priority] = bytes_to_copy;
        sprite_order[priority + bytes_to_copy + 1] = input->jump_index; // put at offset +2
        spr_cnt_main++;
    }
    else SCAN(cb_scan_row);

    // Code to handle shadows under sprites
    // test_shadow: 
    if (!(input->control & SHADOW)) return;

    // LayOut specific fix to avoid memory crash on over populated scenery segments
    if (spr_cnt_main + spr_cnt_shadow >= JUMP_ENTRIES_TOTAL)
    {
        SCAN(cb_scan_full);
        return;
    }

    input->dst_index = spr_cnt_shadow;
    spr_cnt_shadow++;                       // Increment total shadow count
    
    uint8_t pal_dst = input->pal_dst;       // Backup Sprite Colour Palette
    uint8_t shadow = input->shadow;         // and priority and shadow settings
    int16_t x = input->x;                   // and x position
    uint32_t addr = input->addr;            // and original sprite data address
    input->pal_dst = 0;                     // clear colour palette
    input->shadow = 7;                      // Set NEW priority & shadow settings
    
    const uint16_t fix_zoom = input->fix_zoom;  // (the shadow's sprite has the five sizes)
    input->fix_zoom = 0;
    input->x += (input->road_priority * shadow_offset) >> 9; // d0 = sprite z / distance into screen

    if (input->control & TRAFFIC_SPRITE)
    {
        input->addr = outrun.adr.sprite_shadow_small;
        input->x = x;
    }
    else
    {
        input->addr = roms.rom0p->read32(outrun.adr.shadow_frames + 0x3C);
    }

    do_sprite(input);           // Create Shadowed Version Of Sprite For Hardware
    
    input->pal_dst = pal_dst;   // Restore Sprite Colour Palette
    input->shadow = shadow;     // ...and other values
    input->x = x;
    input->addr = addr;
    input->fix_zoom = fix_zoom;
}

void OSprites::do_sprite(oentry* input)
{
    input->control |= DRAW_SPRITE; // Display input sprite

    // Get Correct Output Entry
    osprite* output = &sprite_entries[input->dst_index];

    // Copy address sprite was copied from.
    // todo: pass pointer?
    output->scratch = input->jump_index;

    // Hide Sprite if zoom lookup not set
    if (input->zoom == 0)
    {
        hide_hwsprite(input, output);
        return;
    }

    // Sprite Width/Height Settings
    uint16_t width = 0;
    uint16_t height = 0;
    
    // Set real h/v zoom values
    uint32_t index = (input->zoom * 4);
    output->set_vzoom(ZOOM_LOOKUP[index]); // note we don't increment src_rom here
    output->set_hzoom(ZOOM_LOOKUP[index++]);

    // -------------------------------------------------------------------------
    // Set width & height values using lookup
    // -------------------------------------------------------------------------
    uint16_t lookup_mask = ZOOM_LOOKUP[index++]; // Width/Height lookup helper
    
    // This is the address of the frame required for the level of zoom we're using
    // There are 5 unique frames that are typically used for zoomed sprites.
    // which correspond to different screen sizes
    uint32_t src_offsets = input->addr + ZOOM_LOOKUP[index];

    if (input->fix_zoom)                    // CD32X: one size, zoomed by the hardware alone
    {
        src_offsets = input->addr;
        output->set_vzoom(input->fix_zoom);
        output->set_hzoom(input->fix_zoom);
        width  = (uint16_t)((roms.rom0p->read8(src_offsets + 1) << 9) / input->fix_zoom);
        height = (uint16_t)((roms.rom0p->read8(src_offsets + 3) << 9) / input->fix_zoom);
        if (!height) height = 1;
    }
    else {
    uint16_t d0 = input->draw_props | (input->zoom << 8);
    uint16_t top_bit = d0 & 0x8000;
    d0 &= 0x7FFF; // Clear top bit
    
    if (top_bit == 0)
    {
        if (ZOOM_LOOKUP[index] != SIZE1) // Not largest sized sprite
        {
            lookup_mask += 0x4000;
            d0 = lookup_mask;
        }

        d0 = (d0 & 0xFF00) + roms.rom0p->read8(src_offsets + 1);
        width = roms.rom0p->read8(WH_TABLE + d0);
        d0 = (d0 & 0xFF00) + roms.rom0p->read8(src_offsets + 3);
        height = roms.rom0p->read8(WH_TABLE + d0);
    }
    // loc_9560:
    else
    {
        d0 &= 0x7C00;
        uint16_t h = d0;

        d0 = (d0 & 0xFF00) + roms.rom0p->read8(src_offsets + 1);
        width = roms.rom0p->read8(WH_TABLE + d0);
        d0 &= 0xFF;
        width += d0;
        
        h |= roms.rom0p->read8(src_offsets + 3);
        height = roms.rom0p->read8(WH_TABLE + h);
        h &= 0xFF;
        height += h;

    }
    }
    // loc 9582:
    input->width = width;
    
    // -------------------------------------------------------------------------
    // Set Sprite X & Y Values
    // -------------------------------------------------------------------------
    set_sprite_xy(input, output, width, height);
    
    // Here we need the entire value set by above routine, not just top 0x1FF mask!
    int16_t sprite_x1 = output->get_x();
    int16_t sprite_x2 = sprite_x1 + width;
    int16_t sprite_y1 = output->get_y();
    int16_t sprite_y2 = sprite_y1 + height;

    const uint16_t x1_bounds = 512 + config.s16_x_off;
    const uint16_t x2_bounds = 192 - config.s16_x_off;

    // Hide Sprite if off screen (note bug fix to solve shadow wrapping issue on original game)
    // I think this bug might be permanently fixed with the introduction of widescreen mode
    // as I had to change the storage size of the x-cordinate. 
    // Unsetting fix_bugs may no longer revert to the original behaviour.
    if (sprite_y2 < 256 || sprite_y1 > 479 ||
        sprite_x2 < x2_bounds || (config.engine.fix_bugs ? sprite_x1 >= x1_bounds : sprite_x1 > x1_bounds))
    {
        hide_hwsprite(input, output);
        return;
    }

    // -------------------------------------------------------------------------
    // Set Palette & Sprite Bank Information
    // -------------------------------------------------------------------------
    output->set_pal(input->pal_dst); // Set Sprite Colour Palette
    output->set_offset(roms.rom0p->read16(src_offsets + 8)); // Set Offset within selected sprite bank
    output->set_bank(roms.rom0p->read8(src_offsets + 7) << 1); // Set Sprite Bank Value

    // -------------------------------------------------------------------------
    // Set Sprite Height
    // -------------------------------------------------------------------------
    if (sprite_y1 < 256)
    {
        int16_t y_adj = -(sprite_y1 - 256);
        y_adj *= roms.rom0p->read16(src_offsets + 2); // Width of line data (Unsigned multiply)
        y_adj /= height; // Unsigned divide
        y_adj *= roms.rom0p->read16(src_offsets + 4); // Length of line data (Unsigned multiply)
        output->inc_offset(y_adj);
        output->data[0x0] = (output->data[0x0] & 0xFF00) | 0x100; // Mask on negative y index
        output->set_height((uint8_t) sprite_y2);
    }
    else
    {
        output->set_height((uint8_t) height);
    }
    
    // -------------------------------------------------------------------------
    // Set Sprite Height Taking Elevation Of Road Into Account For Clipping Purposes
    //
    // Word 0: Priority of section
    // Word 1: Height of section
    //
    // Source: 0x9602
    // -------------------------------------------------------------------------

    // Start of priority elevation data in road ram
    uint16_t road_y_index = oroad.road_p0 + 0x280;
    
    // Priority List Not Populated (Flat Elevation)
    if (oroad.road_y[road_y_index + 0] == 0 && oroad.road_y[road_y_index + 1] == 0)
    {
        // set_spr_height:
        if (sprite_y2 > 0x1DF)
            output->sub_height(sprite_y2 - 0x1DF);
    }
    // Priority List Populated (Elevated Section of road)
    else
    {
        // Count number of height_entries
        int16_t height_entry = 0;
        do
        {
            height_entry++;
            road_y_index += 2;
        }
        while (oroad.road_y[road_y_index + 0] != 0 && oroad.road_y[road_y_index + 1] != 0);

        height_entry--;

        do
        {
            road_y_index -= 2;
        }
        while (--height_entry > 0 && input->road_priority > oroad.road_y[road_y_index + 0]);

        // Sprite has higher priority, draw sprite
        if (input->road_priority > oroad.road_y[road_y_index])
        {
            // set_spr_height:
            if (sprite_y2 > 0x1DF)
                output->sub_height(sprite_y2 - 0x1DF);
        }
        // Road has higher priority, clip sprite
        else
        {
            // 9630:
            int16_t road_elevation = -oroad.road_y[road_y_index + 1] + 0x1DF;
            if (sprite_y1 > road_elevation)
            {
                hide_hwsprite(input, output);
                return;
            }
            else if (sprite_y2 <= road_elevation)
            {
                if (sprite_y2 > 0x1DF)
                    output->sub_height(sprite_y2 - 0x1DF);
            }
            else
            {
                output->sub_height(sprite_y2 - road_elevation);
            }
        }
    }

    // cont2:
    set_hrender(input, output, roms.rom0p->read16(src_offsets + 4), width);
    
    // -------------------------------------------------------------------------
    // Set Sprite Pitch & Priority
    // -------------------------------------------------------------------------
    output->set_pitch(roms.rom0p->read8(src_offsets + 5) << 1);
    output->set_priority(input->shadow << 4); // todo: where does this get set?
}

void OSprites::set_sprite_xy(oentry* input, osprite* output, uint16_t width, uint16_t height)
{
    uint8_t anchor = input->draw_props;

    // -------------------------------------------------------------------------
    // Set Y Render Point
    // -------------------------------------------------------------------------

    int16_t y = input->y;

    switch((anchor & 0xC) >> 2)
    {
        // Anchor Center
        case 0:
        case 3:
            height >>= 1;
            y -= height;
            output->set_y(y + 256);
            break;
            
        // Anchor Left
        case 1:
            output->set_y(y + 256);
            break;

        // Anchor Right
        case 2:
            y -= height;
            output->set_y(y + 256);
            break;
    }

    // -------------------------------------------------------------------------
    // Set X Render Point
    // -------------------------------------------------------------------------

    int16_t x = input->x;

    switch(anchor & 0x3)
    {
        // Anchor Center
        case 0:
        case 3:
            width >>= 1;
            x -= width;
            output->set_x(x + 352);
            break;
            
        // Anchor Left
        case 1:
            output->set_x(x + 352);
            break;

        // Anchor Right
        case 2:
            x -= width;
            output->set_x(x + 352);
            break;
    }
}

void OSprites::set_hrender(oentry* input, osprite* output, uint16_t offset, uint16_t width)
{
    uint8_t props = 0x60;
    uint8_t anchor = input->draw_props;

    // Anchor Top Left: Set Backwards & Left To Right Render
    if (anchor & 1)
        props = 0x60;
    // Anchor Bottom Right: Set Forwards & Right To Left Render
    else if (anchor & 2 || input->x < 0)
        props = 0;

    if (input->control & HFLIP)
    {
        if (props == 0) props = 0x40; // If H-Flip & Right To Left Render: Read data backwards
        else props = 0x20; // If H-Flip && Left To Right: Render left to right & Read data forwards
    }

    // setup_bank:

    // if reading forwards, increment the offset
    if ((props & 0x40) == 0)
    {
        output->inc_offset(offset - 1);
    }

    // if right to left, increment the x position
    if ((props & 0x20) == 0)
    {
        output->inc_x(width);
    }

    props |= 0x80; // Set render top to bottom
    output->set_render(props);
}

void OSprites::hide_hwsprite(oentry* input, osprite* output)
{
    input->control &= ~DRAW_SPRITE; // Hide input sprite
    output->hide();
}

void OSprites::blit_sprites()
{
    // V39: straight into the sprite layer's back buffer (was video.write_sprite16 for every word)
    uint16_t* dst = video.sprite_layer->back();
    const osprite* e = sprite_entries;
    for (int16_t i = sprite_count; i >= 0; i--, e++, dst += 8)
    {
        const uint16_t* data = e->data;
        dst[0] = data[0]; dst[1] = data[1]; dst[2] = data[2]; dst[3] = data[3];
        dst[4] = data[4]; dst[5] = data[5]; dst[6] = data[6];
    }
}


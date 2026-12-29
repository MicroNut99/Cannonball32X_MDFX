/***************************************************************************
    Sprite Handling Routines.
    
    - Initializing Sprites from level data.
    - Mapping palettes to sprites.
    - Ordering sprites by priority.
    - Adding shadows to sprites where appropriate.
    - Clipping sprites based on priority in relation to road hardware.
    - Conversion from internal format to output format required by hardware.
    
    Copyright Chris White.
    See license.txt for more details.
***************************************************************************/

#include "../trackloader.hpp"

#include "engine/oanimseq.hpp"
#include "engine/ocrash.hpp"
#include "engine/oferrari.hpp"
#include "engine/olevelobjs.hpp"
#include "engine/osprites.hpp"
#include "engine/otraffic.hpp"
#include "engine/data/ozoom_lookup.hpp"

OSprites osprites;

OSprites::OSprites(void)
{
}

OSprites::~OSprites(void)
{
}

void OSprites::init()
{
    // Set activated number of sprites based on config
    no_sprites = config.engine.level_objects ? SPRITE_ENTRIES : 0x4F;

    // Also handled by clear_palette_data() now
    for (uint16_t i = 0; i < PAL_LOOKUP_LENGTH; i++)
        pal_lookup[i] = 0;

    for (uint16_t i = 0; i < 0x2000; i++)
    {
        sprite_order[i] = 0;
        sprite_order2[i] = 0;
    }

    // Reset hardware entries
    for (uint16_t i = 0; i < JUMP_ENTRIES_TOTAL; i++)
        sprite_entries[i].init();

    for (uint8_t i = 0; i < SPRITE_ENTRIES; i++)
        jump_table[i].init(i);

    // Ferrari + Passenger Sprites
    jump_table[SPRITE_FERRARI].init(SPRITE_FERRARI);        // Ferrari
    jump_table[SPRITE_PASS1].init(SPRITE_PASS1);
    jump_table[SPRITE_PASS2].init(SPRITE_PASS2);
    jump_table[SPRITE_SHADOW].init(SPRITE_SHADOW);          // Shadow Settings
    jump_table[SPRITE_SHADOW].shadow = 7;
    jump_table[SPRITE_SMOKE1].init(SPRITE_SMOKE1);
    jump_table[SPRITE_SMOKE2].init(SPRITE_SMOKE2);

    oferrari.init(&jump_table[SPRITE_FERRARI], &jump_table[SPRITE_PASS1], &jump_table[SPRITE_PASS2], &jump_table[SPRITE_SHADOW]);
    
    // ------------------------------------------------------------------------
    // Traffic in Right Hand Lane At Start of Stage 1
    // ------------------------------------------------------------------------

    for (uint8_t i = SPRITE_TRAFF1; i <= SPRITE_TRAFF8; i++)
    {
        jump_table[i].init(i);      
        jump_table[i].control |= SHADOW;
        jump_table[i].addr = outrun.adr.sprite_porsche; // Initial offset of traffic sprites. Will be changed.
    }

    // ------------------------------------------------------------------------
    // Crash Sprites
    // ------------------------------------------------------------------------

    for (uint8_t i = SPRITE_CRASH; i <= SPRITE_CRASH_PASS2_S; i++)
    {
        jump_table[i].init(i);
    }

    jump_table[SPRITE_CRASH_PASS1].draw_props = oentry::BOTTOM;
    jump_table[SPRITE_CRASH_PASS2].draw_props = oentry::BOTTOM;

    jump_table[SPRITE_CRASH_PASS1_S].shadow     = 7;
    jump_table[SPRITE_CRASH_PASS1_S].addr       = outrun.adr.shadow_data;
    jump_table[SPRITE_CRASH_PASS2_S].shadow     = 7;
    jump_table[SPRITE_CRASH_PASS2_S].draw_props = oentry::BOTTOM;
    jump_table[SPRITE_CRASH_PASS2_S].addr       = outrun.adr.shadow_data;
    
    jump_table[SPRITE_CRASH_SHADOW].shadow     = 7;
    jump_table[SPRITE_CRASH_SHADOW].zoom       = 0x80;
    jump_table[SPRITE_CRASH_SHADOW].draw_props = oentry::BOTTOM;
    jump_table[SPRITE_CRASH_SHADOW].addr       = outrun.adr.shadow_data;

    ocrash.init(
        &jump_table[SPRITE_CRASH], 
        &jump_table[SPRITE_CRASH_SHADOW], 
        &jump_table[SPRITE_CRASH_PASS1],
        &jump_table[SPRITE_CRASH_PASS1_S],
        &jump_table[SPRITE_CRASH_PASS2],
        &jump_table[SPRITE_CRASH_PASS2_S]
    );

    // ------------------------------------------------------------------------
    // Animation Sequence Sprites
    // ------------------------------------------------------------------------

    jump_table[SPRITE_FLAG].init(SPRITE_FLAG);
    for (uint8_t i = SPRITE_RIVAL; i <= SPRITE_RIVAL_P2; i++)
        jump_table[i].init(i);
    oanimseq.init(jump_table);
    
    seg_pos             = 0;
    seg_total_sprites   = 0;
    seg_sprite_freq     = 0;
    seg_spr_offset2     = 0;
    seg_spr_offset1     = 0;
    seg_spr_addr        = 0;

    do_sprite_swap      = false;
    sprite_scroll_speed = 0;
    shadow_offset       = 0;
    sprite_count        = 0;
    spr_cnt_main        = 0;
    spr_cnt_shadow      = 0;

    spr_col_pal         = 0;
    pal_copy_count      = 0;    
}

// Swap Sprite RAM And Update Palette Data
void OSprites::update_sprites()
{
	if (do_sprite_swap)
	{
        do_sprite_swap = false;
        video.sprite_layer->swap();
        copy_palette_data();
	}
}

// Disable All Sprite Entries
// Source: 0x4A50
void OSprites::disable_sprites()
{
    for (uint8_t i = 0; i < SPRITE_ENTRIES; i++)
        jump_table[i].control &= ~OSprites::ENABLE;
}

void OSprites::tick()
{
    sprite_control();
}

// Sprite Control
//
// Source: 3BEE
//
// Notes:
// - Setup Jump Table Entry #2, the sprite control. This in turn is used to control and setup all the sprites.
// - Read 4 Byte Entry From Road_Seg_Adr1 which indicates the upcoming block of sprite data for the level
// - This first block of data specifies the position, total number of sprites in the block we want to try rendering 
//   and appropriate lookup for the sprite number/frequency info.
//
// - This second table in memory specifies the frequency and number of sprites in the sequence. 
//  
// - The second table also contains the actual sprite info (x,y,palette,type). This can be multipled sprites.
//
// ----------------------------------
//
// road_seg_addr1 Format: [4 byte boundaries]
//
// [+0] Road Position [Word]
// [+2] Number Of Sprites In Segment [Byte]
// [+3] Sprite Data Entry Number From Lookup Table * 4 [Byte]
//
// Sprite Master Table Format @ 0x1A43C:
//
// A Table Containing a series of longs. Each address in this table represents:
//
// [+0] Sprite Frequency Value Bitmask [Word]
// [+2] Reload Value For Sprite Info Offset [Word]
// [+4] Start of table with x,y,type,palette etc.
//      This table can appear as many times as desired in each block and follows the format below, starting +4:
//
// -------------------------------------------------
// [+0] [Byte] Bit 0 = H-Flip Sprite
//             Bit 1 = Enable Shadows
//            
//             Bits 4-7 = Routine Draw Number
// [+1] [Byte] Sprite X World Position
// [+2] [Word] Sprite Y World Position
// [+5] [Byte] Sprite Type
// [+7] [Byte] Sprite Palette
//-------------------------------------------------
//
// The Frequency bitmask, for example 111000111 00111000
// rotates left, and whenever a bit is set, a sprite from the sequence is rendered.
//
// When a bit is unset no draw occurs on that call.
//
// The entire sequence can repeat, until the max sprites counter expires.
//
// So the above example would draw 3 sprites in succession, then break for three attempts, then three again etc.

void OSprites::sprite_control()
{
    uint16_t pos = trackloader.read_scenery_pos();

    // Populate next road segment
    if (pos <= oroad.road_pos >> 16)
    {
        seg_pos = pos;                                                          // Position In Level Data [Word]
        seg_total_sprites = trackloader.read_total_sprites();                   // Number of Sprites In Segment
        uint8_t pattern_index = trackloader.read_sprite_pattern_index();        // Block Of Sprites
        trackloader.scenery_offset += 4;                                        // Advance to next scenery point
        
        uint32_t a0 = trackloader.read_scenerymap_table(pattern_index);         // Get Address of Scenery Pattern
        seg_sprite_freq = trackloader.read16(trackloader.scenerymap_data, &a0); // Scenery Frequency
        seg_spr_offset2 = trackloader.read16(trackloader.scenerymap_data, &a0); // Reload value for scenery pattern
        seg_spr_addr = a0;                                                      // Set ROM address for sprite info lookup (x, y, type)
                                                                                // NOTE: Sets to value of a0 itself, not memory location
        seg_spr_offset1 = 0;                                                    // And Clear the offset into the above table
    }

    // Process segment
    if (seg_total_sprites == 0) return;
    if (seg_pos > oroad.road_pos >> 16) return;

    // ------------------------------------------------------------------------
    // Sprite 1
    // ------------------------------------------------------------------------
    // Rotate 16 bit value left. Stick top bit in low bit.
    uint16_t carry = seg_sprite_freq & 0x8000;
    seg_sprite_freq = ((seg_sprite_freq << 1) | ((seg_sprite_freq & 0x8000) >> 15)) & 0xFFFF;

    if (carry)
    {
        seg_total_sprites--;
        seg_spr_offset1 -= 8; //  Decrement rom address offset to point at next sprite [8 byte boundary]
        if (seg_spr_offset1 < 0)
            seg_spr_offset1 = seg_spr_offset2; // Reload sprite info offset value
        olevelobjs.setup_sprites(0x10400);
    }
 
    if (seg_total_sprites == 0)
    {
        seg_pos++;
        return;
    }

    // ------------------------------------------------------------------------
    // Sprite 2 - Second Sprite is slightly set back from the first.
    // ------------------------------------------------------------------------
    carry = seg_sprite_freq & 0x8000;
    seg_sprite_freq = ((seg_sprite_freq << 1) | ((seg_sprite_freq & 0x8000) >> 15)) & 0xFFFF;

    if (carry)
    {
        seg_total_sprites--;
        seg_spr_offset1 -= 8; //  Decrement rom address offset to point at next sprite [8 byte boundary]
        if (seg_spr_offset1 < 0)
            seg_spr_offset1 = seg_spr_offset2; // Reload sprite info offset value
        olevelobjs.setup_sprites(0x10000);
    }

     seg_pos++;
}

// Source: 0x76F4
void OSprites::clear_palette_data()
{
    spr_col_pal = 0;
    for (int16_t i = 0; i < PAL_LOOKUP_LENGTH; i++)
        pal_lookup[i] = 0;
}


// Copy Sprite Palette Data To Palette RAM On Vertical Interrupt
// 
// Source Address: 0x858E
// Input:          Source address in rom of data format
// Output:         None
//

void OSprites::copy_palette_data()
{
    // Return if no palette entries to copy
    if (pal_copy_count <= 0) return;

    for (int16_t i = 0; i < pal_copy_count * 2;)
    {
        // Palette Data Source Offset (aligned to start of 32 byte boundry, * 32)
        uint32_t src_addr = pal_addresses[i++] << 3;
        uint32_t dst_addr = PAL_SPRITES + (pal_addresses[i++] << 5);
        for (uint16_t j = 0; j < 8; j++)
            video.write_pal32(&dst_addr, PALETTE_EXPANSION[src_addr++]);
    }
    pal_copy_count = 0; // All entries copied
}

// Map Palettes from ROM to Palette RAM for a particular sprite.
// 
// Source Address: 0x75EA
// Input:          Sprite
// Output:         None
//
// Prepares RAM for copy_palette_data routine on vint

// Notes:
// 1. Checks lookup table to determine whether relevant palette info is copied to ram. 
//    Return if already cached
// 2. Otherwise set the mapping between ROM and the HW Palette to be used
// 3. pal_copy_count contains the number of entries we need to copy
// 4. pal_addresses contains the address mapping

void OSprites::map_palette(oentry* spr)
{
    uint8_t pal = pal_lookup[spr->pal_src];

    // -----------------------------------
    // Entry is cached. Use entry.
    // -----------------------------------
    if (pal != 0)
    {
        spr->pal_dst = pal;
        return;
    }
    // -----------------------------------
    // Entry is not cached. Need to cache.
    // -----------------------------------

    // Increment hw colour palette entry to use
    if (++spr_col_pal > 0x7F) return;
    
    spr->pal_dst = spr_col_pal; // Set next available hw sprite colour palette
    pal_lookup[spr->pal_src] = spr_col_pal;

    pal_addresses[pal_copy_count * 2] = spr->pal_src;
    pal_addresses[(pal_copy_count * 2) + 1] = spr_col_pal;

    pal_copy_count++;
}

// Setup Sprite Ordering Table & Shadows
// 
// Source Address: 0x77A8
// Input:          Sprite To Copy
// Output:         None
//
// Notes:
// 1/ Reads Sprite-to-Sprite priority of individual sprite
// 2/ Creates ordered sprite table starting at 0x64000
// 3/ The format of this table is detailed in the comments at 0x78B0
// 4/ Optionally adds shadow to sprite if requires
//
// The end result is a table of sprite entries at 0x64000

// (do_spr_order_shadows: ospritesfast.cpp)

// Sprite Copying Routine
// 
// Source Address: 0x78B0
// Input:          None
// Output:         None
//

void OSprites::sprite_copy()
{
    if (spr_cnt_main == 0)
    {
        finalise_sprites();
        return;
    }

    if (spr_cnt_main + spr_cnt_shadow > 0x7F)
    {
        spr_cnt_main = spr_cnt_shadow = 0;
        finalise_sprites();
        return;
    }

    uint32_t spr_cnt_main_copy = spr_cnt_main;

    // look up in sprite_order
    int32_t src_addr = -0x10;

    // copy to sprite_entries
    uint32_t dst_index = 0;

    // Get next relevant entry (number of bytes to copy, followed by indexes of sprites)
    while (spr_cnt_main_copy != 0)
    {
        src_addr += 0x10;
        uint8_t bytes_to_copy = sprite_order[src_addr]; // warning: actually reads a word here normally, so this is wrong

        // Copy the required number of bytes
        if (bytes_to_copy != 0)
        {
            int32_t src_offset = src_addr + 2;

            do
            {
                // Sprite Index To Draw
                sprite_order2[dst_index++] = sprite_order[src_offset++];                
                if (--spr_cnt_main_copy == 0) break; // Loop continues until this is zero.
            }
            // Decrement number of bytes to copy
            while (--bytes_to_copy != 0);
        }

        // Clear number of bytes to copy
        sprite_order[src_addr] = 0; 
    }

    // cont2:
    uint16_t cnt_shadow_copy = spr_cnt_shadow;

    // next_sprite
    for (uint16_t i = 0; i < spr_cnt_main; i++)
    {
        uint16_t jump_index = sprite_order2[i];
        oentry *entry = &jump_table[jump_index];
        entry->dst_index = cnt_shadow_copy;
        cnt_shadow_copy++;
        do_sprite(entry);
    }

    finalise_sprites();
}

// Was originally labelled set_end_marker
// 
// Source Address: 0x7942
// Input:          None
// Output:         None
//

void OSprites::finalise_sprites()
{
    sprite_count = spr_cnt_main + spr_cnt_shadow;
    
    // Set end sprite marker
    sprite_entries[sprite_count].data[0] = 0xFFFF;
    sprite_entries[sprite_count].data[1] = 0xFFFF;

    // TODO: Code to wait for interrupt goes here
    blit_sprites();
    otraffic.traffic_logic();
    otraffic.traffic_sound();
    spr_cnt_main = spr_cnt_shadow = 0;

    // Ready to swap buffer and blit
    do_sprite_swap = true;
}

// Copy Sprite Data to Sprite RAM 
// 
// Source Address: 0x97E4
// Input:          None
// Output:         None
//

// (blit_sprites: ospritesfast.cpp)

// Convert Sprite From Internal Software Format To Hardware Format
// 
// Source Address: 0x94EC
// Input:          Sprite To Copy
// Output:         None
//
// 1. Copies Sprite Information From Jump Table Area To RAM
// 2. Stores In Similar Format To Sprite Hardware, but with 4 extra bytes of scratch data on end
// 3. Note: Mostly responsible for setting x,y,width,height,zoom,pitch,priorities etc.
//
// 0x11ED2: Table of Sprite Addresses for Hardware. Contains:
//
// 5 x 10 bytes. One block for each sprite size lookup. 
// The exact sprite is selected using the ozoom_lookup.hpp table.
//
// + 0 : [Byte] Unused
// + 1 : [Byte] Width Helper Lookup  [Offsets into 0x20000 (the width and height table)]
// + 2 : [Byte] Line Data Width
// + 3 : [Byte] Height Helper Lookup [Offsets into 0x20000 (the width and height table)]
// + 4 : [Byte] Line Data Height
// + 5 : [Byte] Sprite Pitch
// + 7 : [Byte] Sprite Bank
// + 8 : [Word] Offset Within Sprite Bank

// (do_sprite: ospritesfast.cpp)

// Hide Input And Output Entry
// (hide_hwsprite: ospritesfast.cpp)

// Sets Sprite Render Point
// 
// Source Address: 0x967C
// Input:          Jump Table Entry, Output Sprite Entry, Width & Height
// Output:         Updated Sprite Output Entry
//

// (set_sprite_xy: ospritesfast.cpp)

// Determines whether to render sprite left-to-right or right-to-left
// 
// Source Address: 0x96E4
// Input:          Jump Table Entry, Output Sprite Entry, Offset
// Output:         Updated Sprite Output Entry
//
// (set_hrender: ospritesfast.cpp)

// Helper function to vary the move distance, based on the current frame-rate.
void OSprites::move_sprite(oentry* sprite, uint8_t shift)
{
    uint32_t addr = SPRITE_ZOOM_LOOKUP + (((sprite->z >> 16) << 2) | sprite_scroll_speed);
    uint32_t value = roms.rom0.read32(addr) >> shift;

    if (config.tick_fps == 60)
        value >>= 1;
    else if (config.tick_fps == 120)
        value >>= 2;

    sprite->z += value;
}
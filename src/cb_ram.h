/* Circuit Breakers: scene variables that several plugins read (SLUS-00697; scratchpad.md "State values", local).
 * They are offsets into the 2 MB main RAM, so they serve both psx_mod_read_*() on live RAM and an index into a copy
 * of RAM (cb_smooth.c reads its snapshots s_prev and s_cur with them). Each plugin keeps its own scene test on
 * purpose: controls and smooth motion also stop on pages, the longer view does not look at them. */
#ifndef CB_RAM_H
#define CB_RAM_H

#define G_PAGE 0xA6674u      /* u8: pause menu, result page and other pages; 0 = driving */
#define G_FRONT_END 0xA6B24u /* u32: 1 in the menus, course select and mode tunnel; 0 in a race */
#define G_TUNNEL 0xA7318u    /* u32: 1 in the mode-select tunnel */

#endif

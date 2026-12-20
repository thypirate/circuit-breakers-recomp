/* Circuit Breakers: what the drawing plugins need from each other. */

#pragma once
#include <stdint.h>

struct CPUState;
/* cb_distance.c */
uint32_t cb_packet_room(void);   /* free bytes in the current draw buffer */
int cb_distance_active(void);    /* a longer view is drawn: more work per picture */
uint32_t cb_distance_gpu_scale(void);
int cb_cells_more(struct CPUState* cpu, uint32_t queued);      /* may another batch of cells go into the list? */
uint32_t cb_cells_place(uint32_t queued, uint32_t list);       /* offset of the next batch */
uint32_t cb_cells_offset(uint32_t i);                          /* offset of cell i */
uint32_t cb_distance_entry(uint32_t p);                        /* where a packet for entry p is linked in */
/* cb_widescreen.c */
int cb_cells_room(struct CPUState* cpu, uint32_t queued, uint32_t drawn); /* may the neighbours of this cell go into the list? */
/* cb_course.c */
uint32_t cb_course_cells(struct CPUState* cpu);                /* draws all cells after the first; their number, or 0 */
/* cb_smooth.c */
uint32_t cb_smooth_ripple(void);                               /* in-between pictures: added to the water's time */
/* cb_geometry.c */
void cb_ripple(uint32_t point, uint32_t time);                 /* under water: move a finished point sideways */

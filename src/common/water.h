#ifndef POLARIS_WATER_H
#define POLARIS_WATER_H

#include <stdbool.h>
#include <stdint.h>
#include <cairo.h>

/* Faint ink background for Polaris Shell surfaces (shell_flow): like ink
 * hanging in clear water below the header. One density tile is generated
 * once and reused (no live fluid physics); ink is a faint deep shade of the
 * accent, never a solid accent fill. The filled height starts at half full
 * and approaches full exponentially (fairly fast at first, then slower,
 * hours to cover) based on accumulated visible time. Motion is a slow soft
 * swirl. Colour/mask painting uses ATOP so the surface alpha stays exactly
 * at its background-mode/glass budget. */

/* Paints base fill plus ink inside the current cairo clip. t_sec is the
 * accumulated visible flow seconds (see pshell_flow_time); 0 = half full
 * static ink. dark selects the dark-surface shade. */
bool pwater_paint(cairo_t *cr, uint32_t bg, uint32_t accent, double base_alpha,
	double t_sec, bool dark);

/* Filled fraction 0.5..1.0 for accumulated seconds t_sec. */
double pwater_fill_fraction(double t_sec);

/* Wall-clock seconds from CLOCK_MONOTONIC (never fails, 0 on error). */
double pwater_now(void);

#endif

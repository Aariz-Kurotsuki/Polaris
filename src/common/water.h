#ifndef POLARIS_WATER_H
#define POLARIS_WATER_H

#include <stdbool.h>
#include <stdint.h>
#include <cairo.h>

/* Deep-water flow look for Polaris Shell surfaces. Stateless drawing: the
 * caller passes the animation time so a frozen time gives a static water
 * surface (animations off or reduced motion) and flow off simply skips the
 * call. No extra dependencies, no allocations beyond cairo objects. */

/* Paints the water fill inside the current cairo clip: a deep gradient tinted
 * from bg/accent, two drifting caustic light layers and soft moving glints.
 * base_alpha is the surface's normal fill alpha (from pshell_style), so the
 * surface keeps exactly the opacity/glass rules of its background mode.
 * dark selects the dark-surface lightening blend. Returns false when nothing
 * could be painted. */
bool pwater_paint(cairo_t *cr, uint32_t bg, uint32_t accent, double base_alpha,
	double t_sec, bool dark);

/* Wall-clock seconds from CLOCK_MONOTONIC (never fails, 0 on error). */
double pwater_now(void);

#endif

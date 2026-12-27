/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* CIE 1931 XYZ, Y in lux, of light known by its illuminance and colour temperature: the point of that temperature on the Planckian
 * locus in CIE 1960 u, v, as fitted from 1000 to 15000 K by M. Krystek, "An algorithm to calculate correlated colour temperature",
 * Color Research & Application 10 (1985) 38-40. */
#ifndef SENSORS_COLOUR_H
#define SENSORS_COLOUR_H

static inline void sensors_colour_xyz(double kelvin, double lux, double xyz[3])
{
    const double t = kelvin < 1000 ? 1000 : kelvin > 15000 ? 15000 : kelvin;
    const double u = (0.860117757 + 1.54118254e-4 * t + 1.28641212e-7 * t * t) / (1 + 8.42420235e-4 * t + 7.08145163e-7 * t * t);
    const double v = (0.317398726 + 4.22806245e-5 * t + 4.20481691e-8 * t * t) / (1 - 2.89741816e-5 * t + 1.61456053e-7 * t * t);
    xyz[0] = lux * 1.5 * u / v;
    xyz[1] = lux;
    xyz[2] = lux * (4 - u - 10 * v) / (2 * v);
}

#endif

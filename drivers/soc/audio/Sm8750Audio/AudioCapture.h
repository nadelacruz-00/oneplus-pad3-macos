/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Copyright (c) 2026 Leo Zhang. */
#ifndef SM8750_AUDIO_CAPTURE_H
#define SM8750_AUDIO_CAPTURE_H
#include <stdint.h>

/* Input raw 0..100 follows the published linear -36..0 dB map. Mute is
 * separate. Raw zero is exact silence (finite published dB floor -36);
 * raw 1..100 uses the map below. Output keeps its proven safety chain. */
static inline int32_t sm8750_audio_input_q15(int percent)
{
    static const int16_t gain[101] = {
        519, 541, 564, 588, 613, 639, 666, 694, 723, 754, 786, 819, 854, 890, 928,
        967, 1008, 1051, 1095, 1141, 1190, 1240, 1293, 1347, 1404, 1464, 1526, 1590, 1657, 1728,
        1801, 1877, 1956, 2039, 2125, 2215, 2309, 2407, 2509, 2615, 2725, 2841, 2961, 3086, 3217,
        3353, 3495, 3643, 3797, 3958, 4125, 4300, 4482, 4671, 4869, 5075, 5290, 5514, 5747, 5990,
        6244, 6508, 6783, 7070, 7369, 7681, 8006, 8345, 8698, 9066, 9450, 9850, 10267, 10701, 11154,
        11626, 12118, 12631, 13165, 13723, 14303, 14909, 15539, 16197, 16882, 17597, 18342, 19118, 19927, 20770,
        21649, 22565, 23520, 24515, 25553, 26634, 27761, 28936, 30160, 31437, 32767
    };
    return percent < 0 || percent > 100 ? -1 : percent == 0 ? 0 : gain[percent];
}

/* One sample of a recording: the input volume, and the gain that the decimator left out (Q12). */
static inline int16_t sm8750_audio_recorded_sample(int16_t sample, int32_t level_q15, int32_t makeup_q12)
{
    const int64_t one = 32767LL * 4096;
    const int64_t product = (int64_t)sample * level_q15 * makeup_q12;
    const int64_t scaled = (product + (product < 0 ? -one / 2 : one / 2)) / one;
    return (int16_t)(scaled > INT16_MAX ? INT16_MAX : scaled < INT16_MIN ? INT16_MIN : scaled);
}

#endif

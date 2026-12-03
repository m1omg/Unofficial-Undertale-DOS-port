/* portable.h: put in front of every source file (gcc -include portable.h) of the builds that
 * use the project's own math library and number formatting instead of the C library's:
 * UTNOFPU.EXE (no 387 code may be linked or run), the x87 DOS build and the Linux reference
 * build ut_sdl_pm, which then all compute the same bits. */
#ifndef PORTABLE_H
#define PORTABLE_H
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "pmath.h"
#include "pfmt.h"

#undef floor
#undef ceil
#undef trunc
#undef fabs
#undef fmod
#undef sqrt
#undef sin
#undef cos
#undef tan
#undef atan2
#undef pow
#define floor pm_floor
#define ceil pm_ceil
#define trunc pm_trunc
#define fabs pm_fabs
#define fmod pm_fmod
#define sqrt pm_sqrt
#define sin pm_sin
#define cos pm_cos
#define tan pm_tan
#define atan2 pm_atan2
#define pow pm_pow

#undef printf
#undef fprintf
#undef sprintf
#undef snprintf
#undef vprintf
#undef vfprintf
#undef vsprintf
#undef vsnprintf
#undef strtod
#undef atof
#define printf pf_printf
#define fprintf pf_fprintf
#define sprintf pf_sprintf
#define snprintf pf_snprintf
#define vprintf pf_vprintf
#define vfprintf pf_vfprintf
#define vsprintf pf_vsprintf
#define vsnprintf pf_vsnprintf
#define strtod pf_strtod
#define atof pf_atof
#endif

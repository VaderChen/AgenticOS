#pragma once
enum {
#define AOS_COLOR(name, property, hex) name = 0x##hex,
#define AOS_METRIC(name, property, number, unit) name = number,
#include "theme.def"
#undef AOS_COLOR
#undef AOS_METRIC
};

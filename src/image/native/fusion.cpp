// FUS1 reuses LAT1's exact correction and replaces the general-purpose
// fallback with an online color dictionary. Neither stage sees the source file.
#define LAT_SIGNATURE "FUS1"
#define LAT_BASE "DIC1"
#define fit_encode dic_encode
#define fit_decode dic_decode
#define fit_decode_untagged dic_decode_untagged
#define fit_free dic_free
#define lat_encode fus_encode
#define lat_decode fus_decode
#define lat_free fus_free
#include "lattice.cpp"

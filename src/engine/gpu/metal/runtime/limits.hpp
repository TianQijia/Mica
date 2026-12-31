#pragma once
// Private scratch layout. This does not affect the serialized histogram.
namespace gsc_metal {
enum : unsigned {
    histogramCopies = 16,
    lookupWidth = 32,
    paletteBytes = 8192,
    // Each dispatch gets one immutable count word and a GPU-written uint3.
    dispatchCount = 64,
    paletteWorkspace = paletteBytes + dispatchCount * 16
};
}
